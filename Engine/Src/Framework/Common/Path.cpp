#include "pch.h"
#include "Framework/Common/Path.h"
#include "Framework/Core/StringEncoding.h"
#include <stdexcept>

namespace Ailu
{
    namespace PathUtils
    {
        Path FromUtf8(StringView utf8_path)
        {
            Path path;
            if (!TryPathFromUtf8(utf8_path, path))
                throw std::invalid_argument("Path: invalid UTF-8 or embedded NUL");
            return path;
        }

        String ToUtf8(const Path &path)
        {
            String text;
            if (!TryPathToUtf8(path, text))
                throw std::invalid_argument("Path: invalid native encoding or embedded NUL");
            return text;
        }

        bool IsLogicalAssetUri(StringView path)
        {
            return path.starts_with("engine://") || path.starts_with("editor://") || path.starts_with("project://");
        }

        bool NormalizeLogicalAssetUri(StringView uri, String &out_uri)
        {
            out_uri.clear();
            if (!IsLogicalAssetUri(uri) || uri.find('\0') != StringView::npos)
                return false;

            String normalized(uri);
            for (char &character : normalized)
            {
                if (character == '\\')
                    character = '/';
            }

            const size_t scheme_end = normalized.find("://");
            const size_t content_start = scheme_end + 3;
            const bool has_trailing_slash = normalized.size() > content_start && normalized.back() == '/';
            std::vector<StringView> segments;
            size_t segment_start = content_start;
            while (segment_start <= normalized.size())
            {
                const size_t separator = normalized.find('/', segment_start);
                const size_t segment_end = separator == String::npos ? normalized.size() : separator;
                const StringView segment(normalized.data() + segment_start, segment_end - segment_start);
                if (!segment.empty() && segment != ".")
                {
                    if (segment == "..")
                    {
                        if (segments.empty())
                            return false;
                        segments.pop_back();
                    }
                    else
                    {
                        segments.push_back(segment);
                    }
                }

                if (separator == String::npos)
                    break;
                segment_start = separator + 1;
            }

            out_uri.assign(normalized.data(), content_start);
            for (const StringView segment : segments)
            {
                if (out_uri.size() > content_start)
                    out_uri.push_back('/');
                out_uri.append(segment.data(), segment.size());
            }
            if (has_trailing_slash && out_uri.size() > content_start)
                out_uri.push_back('/');
            return true;
        }

        bool TryPathFromUtf8(StringView utf8_path, Path &out_path)
        {
            out_path.clear();
            if (utf8_path.find('\0') != StringView::npos)
                return false;

            WString wide_path;
            if (!Utf8ToWide(utf8_path, wide_path))
                return false;

            out_path = Path(wide_path);
            return true;
        }

        bool TryPathToUtf8(const Path &path, String &out_utf8_path)
        {
            out_utf8_path.clear();

            const WString native_path = path.wstring();
            if (native_path.find(L'\0') != WString::npos)
                return false;

            return WideToUtf8(WStringView(native_path.data(), native_path.size()), out_utf8_path);
        }

        bool IsSystemPath(const Path &path)
        {
            return path.is_absolute();
        }

        namespace
        {
            template<typename TString>
            void NormalizePathSeparators(TString &path)
            {
                using CharT = typename TString::value_type;
                constexpr CharT kBackwardSlash = static_cast<CharT>('\\');
                constexpr CharT kForwardSlash = static_cast<CharT>('/');

                for (auto &ch : path)
                {
                    if (ch == kBackwardSlash)
                    {
                        ch = kForwardSlash;
                    }
                }

                size_t protected_prefix_length = 0;
                if (path.size() >= 2 && path[0] == kForwardSlash && path[1] == kForwardSlash)
                    protected_prefix_length = 2;
                for (size_t i = 0; i + 2 < path.size(); ++i)
                {
                    if (path[i] == static_cast<CharT>(':') && path[i + 1] == kForwardSlash &&
                        path[i + 2] == kForwardSlash)
                    {
                        protected_prefix_length = i + 3;
                        break;
                    }
                }

                size_t pos = protected_prefix_length;
                TString duplicated_sep(2, kForwardSlash);
                TString normalized_sep(1, kForwardSlash);
                while ((pos = path.find(duplicated_sep, pos)) != TString::npos)
                {
                    path.replace(pos, 2, normalized_sep);
                }
            }
        }

        bool IsSystemPath(const String &path)
        {
            return path.find_first_of(":") == 1;
        }

        bool IsSystemPath(const WString &path)
        {
            return path.find_first_of(L":") == 1;
        }

        bool IsInAssetFolder(const WString &path)
        {
            return path.find(L"Res/") != path.npos || path.find(L"Res\\") != path.npos;
        }

        bool IsInAssetFolder(const String &path)
        {
            return path.find("Res/") != path.npos || path.find("Res\\") != path.npos;
        }

        WString Parent(const WString &path)
        {
            return std::filesystem::path(path).parent_path().wstring().append(L"/");
        }

        String Parent(const String &path)
        {
            return std::filesystem::path(path).parent_path().string().append("/");
        }

        String ExtractAssetPath(const String &path)
        {
            auto p1 = path.find("Res/");
            auto p2 = path.find("Res\\");
            if (p1 != path.npos)
            {
                return path.substr(p1 + 4);
            }
            if (p2 != path.npos)
            {
                return path.substr(p2 + 4);
            }
            return path;
        }

        WString ExtractAssetPath(const WString &path)
        {
            auto p1 = path.find(L"Res/");
            auto p2 = path.find(L"Res\\");
            if (p1 != path.npos)
            {
                return path.substr(p1 + 4);
            }
            if (p2 != path.npos)
            {
                return path.substr(p2 + 4);
            }
            return path;
        }

        String FormatFilePath(const String &file_path)
        {
            std::string formattedPath = file_path;
            NormalizePathSeparators(formattedPath);
            return formattedPath;
        }

        WString FormatFilePath(const WString &file_path)
        {
            std::wstring formattedPath = file_path;
            NormalizePathSeparators(formattedPath);
            return formattedPath;
        }

        void FormatFilePathInPlace(WString &file_path)
        {
            NormalizePathSeparators(file_path);
        }

        void FormatFilePathInPlace(String &file_path)
        {
            NormalizePathSeparators(file_path);
        }

        std::filesystem::path ResolveRelPath(const std::filesystem::path &relative_path, const std::filesystem::path &base_path)
        {
            std::error_code error;
            std::filesystem::path absolute_base_path = std::filesystem::absolute(base_path, error);
            if (error)
                return {};
            std::filesystem::path combined_path = absolute_base_path / relative_path;
            const std::filesystem::path canonical_path = std::filesystem::weakly_canonical(combined_path, error);
            return error ? combined_path.lexically_normal() : canonical_path;
        }

        WString ToPlatformPath(const WString &sys_path)
        {
#ifdef AL_PLATFORM_WINDOWS
            auto convertedPath = sys_path;
            // 使用循环替换所有的斜杠
            for (size_t i = 0; i < convertedPath.length(); ++i)
            {
                if (convertedPath[i] == L'/')
                {
                    convertedPath[i] = L'\\';
                }
            }
            return convertedPath;
#else
            return sys_path;
#endif// AL_PLATFORM_WINDOWS
            return sys_path;
        }
        WString GetFileName(WStringView file_path, bool include_ext)
        {
            const size_t name_start = file_path.find_last_of(L"/\\") + 1;
            if (name_start >= file_path.size())
                return {};
            if (include_ext)
                return WString(file_path.substr(name_start));

            const size_t dot_pos = file_path.find_last_of(L'.');
            if (dot_pos == WStringView::npos || dot_pos <= name_start)
                return WString(file_path.substr(name_start));
            return WString(file_path.substr(name_start, dot_pos - name_start));
        }

        String GetFileName(StringView file_path, bool include_ext)
        {
            const size_t name_start = file_path.find_last_of("/\\") + 1;
            if (name_start >= file_path.size())
                return {};
            if (include_ext)
                return String(file_path.substr(name_start));

            const size_t dot_pos = file_path.find_last_of('.');
            if (dot_pos == StringView::npos || dot_pos <= name_start)
                return String(file_path.substr(name_start));
            return String(file_path.substr(name_start, dot_pos - name_start));
        }

        WString RenameFile(const WString &asset_path, WString new_name)
        {
            auto path_without_file_name = asset_path.substr(0, asset_path.find_last_of(L"/") + 1);
            path_without_file_name += new_name;
            auto ext = asset_path.substr(asset_path.find_last_of(L"."));
            path_without_file_name += ext;
            return path_without_file_name;
        }

        WString ExtractExt(const WString &asset_path)
        {
            if (auto dot_pos = asset_path.find_last_of(L"."); dot_pos != asset_path.npos)
                return asset_path.substr(dot_pos);
            return WString();
        }

        WString ExtarctDirectory(const WString &asset_path)
        {
            WString dir = asset_path;
            FormatFilePathInPlace(dir);
            return dir.substr(0, dir.find_last_of(L"/") + 1);
        }

        WString NormalizePathWithoutTrailingSlash(const WString &path)
        {
            WString normalized = FormatFilePath(path);
            while (!normalized.empty() && normalized.back() == L'/')
                normalized.pop_back();
            return normalized;
        }

        String NormalizePathWithoutTrailingSlash(const String &path)
        {
            String normalized = FormatFilePath(path);
            while (!normalized.empty() && normalized.back() == '/')
                normalized.pop_back();
            return normalized;
        }

        WString NormalizeDirectoryPath(const WString &path)
        {
            WString normalized = FormatFilePath(path);
            if (!normalized.empty() && normalized.back() != L'/')
                normalized.push_back(L'/');
            return normalized;
        }

        String NormalizeDirectoryPath(const String &path)
        {
            String normalized = FormatFilePath(path);
            if (!normalized.empty() && normalized.back() != '/')
                normalized.push_back('/');
            return normalized;
        }

        WString NormalizeRelativeDirectory(const WString &path)
        {
            WString result = FormatFilePath(path);
            while (!result.empty() && result.front() == L'/')
                result.erase(result.begin());
            while (!result.empty() && result.back() == L'/')
                result.pop_back();
            return result;
        }

        String NormalizeRelativeDirectory(const String &path)
        {
            String result = FormatFilePath(path);
            while (!result.empty() && result.front() == '/')
                result.erase(result.begin());
            while (!result.empty() && result.back() == '/')
                result.pop_back();
            return result;
        }

    } // namespace PathUtils
}
