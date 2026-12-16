#pragma once

#include "Assets/AssetPersistence.h"
#include "Framework/Common/Path.h"
#include "Framework/Common/Profiler.h"
#include <Windows.h>
#include <wincrypt.h>
#include <array>
#include <algorithm>
#include <cstring>
#include <cwctype>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <tuple>
#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>

namespace Ailu::AssetBatchInternal
{
    struct ContentIdentity
    {
        u64 _size = 0u;
        String _hash;
        bool _exists = false;
        bool operator==(const ContentIdentity &) const = default;
    };

    // One owner-local provider serves independent per-file hash objects; it retains no digest or file content.
    class CryptoProvider final
    {
    public:
        CryptoProvider() noexcept
        {
            CpuDiagnosticScope diagnostic_scope("asset.batch.crypto_provider_acquire");
            CryptAcquireContextW(&_provider, nullptr, nullptr, PROV_RSA_AES, CRYPT_VERIFYCONTEXT);
        }
        ~CryptoProvider() noexcept
        {
            CpuDiagnosticScope diagnostic_scope("asset.batch.crypto_provider_release");
            if (_provider)
                CryptReleaseContext(_provider, 0u);
        }
        CryptoProvider(const CryptoProvider &) = delete;
        CryptoProvider &operator=(const CryptoProvider &) = delete;
        HCRYPTPROV Handle() const noexcept { return _provider; }
    private:
        HCRYPTPROV _provider = 0u;
    };

    class Sha256 final
    {
    public:
        explicit Sha256(const CryptoProvider &provider) noexcept
        {
            CpuDiagnosticScope diagnostic_scope("asset.batch.hash_create");
            if (provider.Handle())
                CryptCreateHash(provider.Handle(), CALG_SHA_256, 0u, 0u, &_hash);
        }
        ~Sha256() noexcept
        {
            CpuDiagnosticScope diagnostic_scope("asset.batch.hash_destroy");
            if (_hash)
                CryptDestroyHash(_hash);
        }
        Sha256(const Sha256 &) = delete;
        Sha256 &operator=(const Sha256 &) = delete;
        bool Add(const void *bytes, size_t size)
        {
            const auto *cursor = static_cast<const BYTE *>(bytes);
            while (size != 0u)
            {
                const DWORD count = static_cast<DWORD>(std::min<size_t>(size, 64u * 1024u));
                if (!_hash || !CryptHashData(_hash, cursor, count, 0u))
                    return false;
                cursor += count;
                size -= count;
            }
            return _hash != 0u;
        }
        bool Finish(String &hash)
        {
            std::array<BYTE, 32u> digest{};
            DWORD size = static_cast<DWORD>(digest.size());
            if (!_hash || !CryptGetHashParam(_hash, HP_HASHVAL, digest.data(), &size, 0u) || size != digest.size())
                return false;
            constexpr char kDigits[] = "0123456789abcdef";
            hash.resize(digest.size() * 2u);
            for (size_t index = 0u; index < digest.size(); ++index)
            {
                hash[index * 2u] = kDigits[digest[index] >> 4u];
                hash[index * 2u + 1u] = kDigits[digest[index] & 15u];
            }
            return true;
        }
    private:
        HCRYPTHASH _hash = 0u;
    };

    inline bool IdentifyBytes(const CryptoProvider &provider, const void *bytes, size_t size, ContentIdentity &identity)
    {
        CpuDiagnosticScope diagnostic_scope("asset.batch.hash_bytes", size);
        Sha256 hash(provider);
        identity = {};
        identity._size = size;
        identity._exists = true;
        return hash.Add(bytes, size) && hash.Finish(identity._hash);
    }

    struct FileStamp
    {
        u32 _volume = 0u;
        u64 _file_id = 0u;
        u64 _size = 0u;
        u64 _write_time = 0u;
        bool operator==(const FileStamp &) const = default;
        bool operator<(const FileStamp &other) const noexcept
        {
            return std::tie(_volume, _file_id, _size, _write_time) < std::tie(other._volume, other._file_id, other._size, other._write_time);
        }
        static bool Read(HANDLE file, FileStamp &stamp) noexcept
        {
            BY_HANDLE_FILE_INFORMATION information{};
            if (!GetFileInformationByHandle(file, &information)
                || (information.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0u)
                return false;
            stamp = {information.dwVolumeSerialNumber,
                (static_cast<u64>(information.nFileIndexHigh) << 32u) | information.nFileIndexLow,
                (static_cast<u64>(information.nFileSizeHigh) << 32u) | information.nFileSizeLow,
                (static_cast<u64>(information.ftLastWriteTime.dwHighDateTime) << 32u) | information.ftLastWriteTime.dwLowDateTime};
            return stamp._volume != 0u && stamp._file_id != 0u;
        }
    };

    // Operation-local observation only; path checks remain live. Preserving every stamp field while changing bytes is outside this contract.
    class FileHashProofCache final
    {
    public:
        bool Find(const Path &path, const FileStamp &stamp, ContentIdentity &identity) noexcept
        {
            if (!_state)
                return false;
            try
            {
                const auto found = _state->_entries.find(std::filesystem::absolute(path).lexically_normal().native());
                if (found == _state->_entries.end() || found->second._stamp != stamp)
                    return false;
                identity._hash.assign(found->second._digest.data(), found->second._digest.size());
                identity._size = stamp._size;
                identity._exists = true;
                return true;
            }
            catch (...)
            {
                _state.reset();
                CpuDiagnosticCollector::Count("asset.batch.hash_cache_failures");
                return false;
            }
        }
        void Remember(const Path &path, const FileStamp &stamp, const ContentIdentity &identity) noexcept
        {
            try
            {
                if (identity._hash.size() != 64u)
                    return;
                if (!_state)
                    _state = std::make_unique<State>();
                const Path absolute = std::filesystem::absolute(path).lexically_normal();
                const auto existing = _state->_entries.find(absolute.native());
                if (existing == _state->_entries.end() && _state->_entries.size() >= 4096u)
                {
                    CpuDiagnosticCollector::Count("asset.batch.hash_cache_limit");
                    return;
                }
                if (!ReliableVolume(absolute, stamp))
                {
                    CpuDiagnosticCollector::Count("asset.batch.hash_cache_volume_unavailable");
                    return;
                }
                Entry entry;
                entry._stamp = stamp;
                std::copy_n(identity._hash.data(), entry._digest.size(), entry._digest.data());
                _state->_entries.insert_or_assign(absolute.native(), entry);
            }
            catch (...)
            {
                _state.reset();
                CpuDiagnosticCollector::Count("asset.batch.hash_cache_failures");
            }
        }
        void Clear() noexcept { _state.reset(); }
        void ClearFileProofs() noexcept
        {
            if (_state)
                _state->_entries.clear();
        }
    private:
        struct Entry
        {
            FileStamp _stamp;
            std::array<char, 64u> _digest{};
        };
        struct VolumeTrust
        {
            u32 _serial = 0u;
            bool _reliable = false;
        };
        struct State
        {
            std::map<WString, Entry> _entries;
            std::map<WString, VolumeTrust> _volumes;
            std::map<std::pair<WString, u32>, bool> _directories;
        };
        bool ReliableVolume(const Path &path, const FileStamp &stamp)
        {
            CpuDiagnosticScope diagnostic_scope("asset.batch.hash_volume_qualification");
            const auto directory = std::make_pair(path.parent_path().native(), stamp._volume);
            const auto known_directory = _state->_directories.find(directory);
            if (known_directory != _state->_directories.end())
            {
                CpuDiagnosticCollector::Count("asset.batch.hash_directory_qualification_hits");
                return known_directory->second;
            }
            CpuDiagnosticCollector::Count("asset.batch.hash_directory_qualification_misses");
            if (_state->_directories.size() >= 4096u)
            {
                CpuDiagnosticCollector::Count("asset.batch.hash_directory_qualification_limit");
                return false;
            }
            const bool reliable = ResolveReliableVolume(path, stamp);
            _state->_directories.emplace(directory, reliable);
            return reliable;
        }
        bool ResolveReliableVolume(const Path &path, const FileStamp &stamp)
        {
            std::array<wchar_t, 32768u> root{};
            std::array<wchar_t, 64u> name{};
            if (!GetVolumePathNameW(path.c_str(), root.data(), static_cast<DWORD>(root.size()))
                || GetDriveTypeW(root.data()) != DRIVE_FIXED
                || !GetVolumeNameForVolumeMountPointW(root.data(), name.data(), static_cast<DWORD>(name.size())))
                return false;
            const auto known = _state->_volumes.find(name.data());
            if (known != _state->_volumes.end() && known->second._serial == stamp._volume)
                return known->second._reliable;
            if (_state->_volumes.size() >= 4096u)
                return false;
            std::array<wchar_t, 32u> filesystem{};
            DWORD serial = 0u;
            CpuDiagnosticScope query_scope("asset.batch.hash_filesystem_query");
            if (!GetVolumeInformationW(root.data(), nullptr, 0u, &serial, nullptr, nullptr, filesystem.data(), static_cast<DWORD>(filesystem.size()))
                || serial != stamp._volume)
                return false;
            const bool reliable = CompareStringOrdinal(filesystem.data(), -1, L"NTFS", -1, TRUE) == CSTR_EQUAL
                || CompareStringOrdinal(filesystem.data(), -1, L"ReFS", -1, TRUE) == CSTR_EQUAL;
            _state->_volumes.insert_or_assign(name.data(), VolumeTrust{serial, reliable});
            return reliable;
        }
        std::unique_ptr<State> _state;
    };

    inline bool IdentifyFile(const CryptoProvider &provider, FileHashProofCache &cache, const Path &path, ContentIdentity &identity,
                             bool remember_result = true)
    {
        CpuDiagnosticScope diagnostic_scope("asset.batch.hash_file");
        identity = {};
        const DWORD attributes = GetFileAttributesW(path.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES)
            return GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND;
        if ((attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0u)
            return false;
        const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0u, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return false;
        FileStamp before{}, after{};
        const bool has_stamp = FileStamp::Read(file, before);
        if (has_stamp && cache.Find(path, before, identity))
        {
            if (FileStamp::Read(file, after) && before == after)
            {
                CloseHandle(file);
                CpuDiagnosticCollector::Count("asset.batch.hash_cache_hits");
                CpuDiagnosticCollector::Count("asset.batch.hash_cache_bytes_reused", identity._size);
                return true;
            }
            cache.Clear();
        }
        identity = {};
        CpuDiagnosticCollector::Count("asset.batch.hash_cache_misses");
        if (!has_stamp)
            CpuDiagnosticCollector::Count("asset.batch.hash_cache_stamp_unavailable");
        Sha256 hash(provider);
        std::array<u8, 64u * 1024u> buffer{};
        bool good = true;
        DWORD count = 0u;
        for (;;)
        {
            if (!ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr))
            {
                good = false;
                break;
            }
            if (count == 0u)
                break;
            identity._size += count;
            if (!hash.Add(buffer.data(), count))
            {
                good = false;
                break;
            }
        }
        const bool stable_stamp = has_stamp && FileStamp::Read(file, after) && before == after;
        CloseHandle(file);
        CpuDiagnosticCollector::Count("asset.batch.hash_file_bytes", identity._size);
        identity._exists = true;
        if (!good || !hash.Finish(identity._hash))
            return false;
        if (remember_result && stable_stamp && identity._size == before._size)
            cache.Remember(path, before, identity);
        return true;
    }

    inline bool EqualFiles(const Path &left, const Path &right)
    {
        std::ifstream first(left, std::ios::binary), second(right, std::ios::binary);
        std::array<char, 64u * 1024u> first_bytes{}, second_bytes{};
        if (!first || !second)
            return false;
        do
        {
            first.read(first_bytes.data(), first_bytes.size());
            second.read(second_bytes.data(), second_bytes.size());
            if (first.gcount() != second.gcount() || std::memcmp(first_bytes.data(), second_bytes.data(), first.gcount()) != 0)
                return false;
        } while (first.good() && second.good());
        return first.eof() && second.eof();
    }

    inline bool CopyAtomically(const Path &source, const Path &target, bool replace = true)
    {
        Path temporary = target;
        temporary += Path(".pending-" + Guid::Generate().ToString());
        if (!CopyFileW(source.c_str(), temporary.c_str(), TRUE))
        {
            DeleteFileW(temporary.c_str());
            return false;
        }
        SetFileAttributesW(temporary.c_str(), FILE_ATTRIBUTE_NORMAL);
        const bool copied = MoveFileExW(temporary.c_str(), target.c_str(),
            (replace ? MOVEFILE_REPLACE_EXISTING : 0u) | MOVEFILE_WRITE_THROUGH) != FALSE;
        if (!copied)
            DeleteFileW(temporary.c_str());
        return copied;
    }

    struct JournalFile
    {
        Path _path;
        Path _backup;
        u32 _item = UINT32_MAX;
        ContentIdentity _old;
        ContentIdentity _new;
        ContentIdentity _transition;
        bool _read_only = false;
    };

    struct Journal
    {
        CryptoProvider _crypto;
        mutable FileHashProofCache _hashes;
        Path _path;
        Path _asset_root;
        Path _database_path;
        String _id;
        u32 _item_count = 0u;
        u32 _published_count = 0u;
        bool _committed = false;
        Vector<JournalFile> _files;

        static WString PathKey(const Path &path)
        {
            const WString &native = path.native();
            const int length = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, native.data(), static_cast<int>(native.size()),
                                             nullptr, 0, nullptr, nullptr, 0u);
            if (length <= 0)
                throw std::runtime_error("Cannot canonicalize a batch path");
            WString key(static_cast<size_t>(length), L'\0');
            if (LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, native.data(), static_cast<int>(native.size()),
                              key.data(), length, nullptr, nullptr, 0u) != length)
                throw std::runtime_error("Cannot canonicalize a batch path");
            return key;
        }

        static Path Location(const Path &database)
        {
            Path path = database;
            path += L".asset-batch-journal.json";
            return path;
        }
        static Path BackupPath(const Path &target, StringView id, size_t index)
        {
            Path path = target;
            path += Path(".batch-backup-" + String(id) + "-" + std::to_string(index));
            return path;
        }
        bool SafePath(const Path &path, bool backup = false) const
        {
            CpuDiagnosticScope diagnostic_scope("asset.batch.validate_path");
            const Path normalized = path.lexically_normal();
            if (!normalized.is_absolute() || normalized != path)
                return false;
            for (const auto &part : normalized.relative_path())
            {
                const WString text = part.native();
                if (text.empty() || text.back() == L'.' || text.back() == L' ' || text.find(L'~') != WString::npos
                    || std::any_of(text.begin(), text.end(), [](wchar_t value)
                        { return value < 32 || WStringView(L"<>:\"|?*").find(value) != WStringView::npos; }))
                    return false;
                const WString base = PathKey(Path(text.substr(0u, text.find(L'.'))));
                if (base == L"CON" || base == L"PRN" || base == L"AUX" || base == L"NUL"
                    || (base.size() == 4u && (base.starts_with(L"COM") || base.starts_with(L"LPT"))
                        && ((base[3] >= L'1' && base[3] <= L'9') || base[3] == L'\u00b9' || base[3] == L'\u00b2' || base[3] == L'\u00b3')))
                    return false;
            }
            const bool control_path = normalized == _database_path || normalized == Location(_database_path)
                || (backup && normalized.parent_path() == _database_path.parent_path()
                    && normalized.filename().native().starts_with(_database_path.filename().native() + L".batch-backup-"));
            if (!control_path)
            {
                const Path relative = normalized.lexically_relative(_asset_root);
                if (relative.empty() || relative.is_absolute() || *relative.begin() == L"..")
                    return false;
            }
            for (Path current = normalized; !current.empty(); current = current.parent_path())
            {
                const DWORD attributes = GetFileAttributesW(current.c_str());
                if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u)
                    return false;
                if (current == current.root_path())
                    break;
            }
            return true;
        }
        bool Save() const
        {
            CpuDiagnosticScope diagnostic_scope("asset.batch.journal_save");
            CpuDiagnosticScope serialize_scope("asset.batch.journal_serialize");
            rapidjson::StringBuffer buffer;
            rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
            const auto text = [&writer](StringView value) { writer.String(value.data(), static_cast<rapidjson::SizeType>(value.size())); };
            const auto identity = [&writer, &text](const ContentIdentity &value)
            {
                writer.StartObject();
                writer.Key("exists"); writer.Bool(value._exists);
                writer.Key("size"); writer.Uint64(value._size);
                writer.Key("sha256"); text(value._hash);
                writer.EndObject();
            };
            writer.StartObject();
            writer.Key("version"); writer.Uint(1u);
            writer.Key("id"); text(_id);
            writer.Key("asset_root"); text(PathUtils::ToUtf8(_asset_root));
            writer.Key("database"); text(PathUtils::ToUtf8(_database_path));
            writer.Key("item_count"); writer.Uint(_item_count);
            writer.Key("published_count"); writer.Uint(_published_count);
            writer.Key("committed"); writer.Bool(_committed);
            writer.Key("files"); writer.StartArray();
            for (const auto &file : _files)
            {
                writer.StartObject();
                writer.Key("path"); text(PathUtils::ToUtf8(file._path));
                writer.Key("backup"); text(PathUtils::ToUtf8(file._backup));
                writer.Key("item"); writer.Uint(file._item);
                writer.Key("read_only"); writer.Bool(file._read_only);
                writer.Key("old"); identity(file._old);
                writer.Key("new"); identity(file._new);
                writer.Key("transition"); identity(file._transition);
                writer.EndObject();
            }
            writer.EndArray(); writer.EndObject();
            serialize_scope.Finish();
            return buffer.GetSize() <= 1024u * 1024u && SaveAssetTextAtomically(StringView(buffer.GetString(), buffer.GetSize()), _path);
        }
        bool Load(const Path &database, const Path &asset_root, String &error)
        {
            _files.clear();
            _database_path = std::filesystem::absolute(database).lexically_normal();
            _asset_root = std::filesystem::absolute(asset_root).lexically_normal();
            _path = Location(_database_path);
            std::error_code ec;
            if (!SafePath(_database_path) || !SafePath(_path) || std::filesystem::file_size(_path, ec) > 1024u * 1024u || ec)
                return false;
            std::ifstream input(_path, std::ios::binary);
            String bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
            rapidjson::Document document;
            document.Parse(bytes.data(), bytes.size());
            if (document.HasParseError() || !document.IsObject())
                return false;
            const auto string = [](const auto &object, const char *name, String &value)
            {
                const auto field = object.FindMember(name);
                if (field == object.MemberEnd() || !field->value.IsString())
                    return false;
                value.assign(field->value.GetString(), field->value.GetStringLength());
                return value.size() <= 32768u;
            };
            const auto identity = [&string](const auto &object, ContentIdentity &value)
            {
                if (!object.IsObject() || !object.HasMember("exists") || !object["exists"].IsBool()
                    || !object.HasMember("size") || !object["size"].IsUint64() || !string(object, "sha256", value._hash))
                    return false;
                value._exists = object["exists"].GetBool();
                value._size = object["size"].GetUint64();
                return value._exists ? value._hash.size() == 64u && value._hash.find_first_not_of("0123456789abcdef") == String::npos
                                     : value._hash.empty() && value._size == 0u;
            };
            String database_text, root_text;
            if (!document.HasMember("version") || !document["version"].IsUint() || document["version"].GetUint() != 1u
                || !string(document, "id", _id) || _id.size() != 36u
                || _id.find_first_not_of("0123456789abcdef-") != String::npos || !string(document, "database", database_text)
                || !string(document, "asset_root", root_text) || PathUtils::FromUtf8(database_text) != _database_path
                || PathUtils::FromUtf8(root_text) != _asset_root || !document.HasMember("item_count") || !document["item_count"].IsUint()
                || !document.HasMember("published_count") || !document["published_count"].IsUint() || !document.HasMember("committed")
                || !document["committed"].IsBool() || !document.HasMember("files") || !document["files"].IsArray())
                return false;
            _item_count = document["item_count"].GetUint();
            _published_count = document["published_count"].GetUint();
            _committed = document["committed"].GetBool();
            if (_item_count == 0u || _item_count > 128u || _published_count > _item_count || document["files"].Size() > 1024u)
                return false;
            std::set<WString> paths;
            u32 database_entries = 0u;
            for (const auto &row : document["files"].GetArray())
            {
                JournalFile file;
                String path, backup;
                if (!row.IsObject() || !string(row, "path", path) || !string(row, "backup", backup)
                    || !row.HasMember("item") || !row["item"].IsUint() || !row.HasMember("read_only") || !row["read_only"].IsBool()
                    || !row.HasMember("old") || !row.HasMember("new")
                    || !row.HasMember("transition") || !identity(row["old"], file._old) || !identity(row["new"], file._new)
                    || !identity(row["transition"], file._transition))
                    return false;
                file._path = PathUtils::FromUtf8(path);
                file._backup = PathUtils::FromUtf8(backup);
                file._item = row["item"].GetUint();
                file._read_only = row["read_only"].GetBool();
                const bool database_entry = file._path == _database_path;
                database_entries += database_entry ? 1u : 0u;
                if (!SafePath(file._path) || file._path == _path || !file._new._exists || !paths.insert(PathKey(file._path)).second
                    || database_entry != (file._item == UINT32_MAX) || (file._item >= _item_count && file._item != UINT32_MAX)
                    || (file._read_only && (!database_entry || !file._old._exists || file._old != file._new
                        || file._transition._exists || !file._backup.empty()))
                    || (file._old._exists && !file._read_only && file._backup != BackupPath(file._path, _id, _files.size()))
                    || (!file._old._exists && !file._backup.empty()) || file._backup == _path
                    || (!file._backup.empty() && !SafePath(file._backup, true)))
                    return false;
                _files.push_back(std::move(file));
            }
            error.clear();
            return !_files.empty() && database_entries == 1u;
        }
        bool Verify(String &error) const
        {
            CpuDiagnosticScope diagnostic_scope("asset.batch.journal_verify");
            for (const auto &file : _files)
            {
                ContentIdentity current, backup;
                if (!SafePath(file._path) || !IdentifyFile(_crypto, _hashes, file._path, current)
                    || (current != file._old && current != file._new && (!file._transition._exists || current != file._transition)))
                {
                    error = "Batch target has unknown bytes or unsafe path: " + PathUtils::ToUtf8(file._path);
                    return false;
                }
                const auto &committed = file._item < _published_count || file._item == UINT32_MAX ? file._new : file._old;
                if (_committed && current != committed)
                {
                    error = "Committed batch target changed outside the transaction: " + PathUtils::ToUtf8(file._path);
                    return false;
                }
                if (file._old._exists && !file._read_only && (!SafePath(file._backup, true) || !IdentifyFile(_crypto, _hashes, file._backup, backup)
                    || (backup._exists ? backup != file._old : !_committed && current != file._old)))
                {
                    error = "Batch backup does not match the original bytes: " + PathUtils::ToUtf8(file._backup);
                    return false;
                }
            }
            return true;
        }
        bool Restore(u32 keep_prefix, bool restore_index, String &error) const
        {
            if (!Verify(error))
                return false;
            for (const auto &file : _files)
            {
                if (file._read_only || file._item < keep_prefix || (file._item == UINT32_MAX && !restore_index))
                    continue;
                ContentIdentity current;
                if (!IdentifyFile(_crypto, _hashes, file._path, current)
                    || (current != file._old && current != file._new && (!file._transition._exists || current != file._transition)))
                    return false;
                if (current == file._old)
                    continue;
                if (file._old._exists ? !CopyAtomically(file._backup, file._path) : DeleteFileW(file._path.c_str()) == FALSE)
                {
                    error = "Batch file restoration failed: " + PathUtils::ToUtf8(file._path);
                    return false;
                }
            }
            return true;
        }
        bool Cleanup(String &error) const
        {
            if (!Verify(error))
                return false;
            for (const auto &file : _files)
            {
                if (!file._backup.empty() && !DeleteFileW(file._backup.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND)
                {
                    error = "Batch backup cleanup failed: " + PathUtils::ToUtf8(file._backup);
                    return false;
                }
            }
            if (!DeleteFileW(_path.c_str()))
            {
                error = "Batch journal cleanup failed";
                return false;
            }
            return true;
        }
    };
}
