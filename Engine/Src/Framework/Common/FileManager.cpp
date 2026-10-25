#include "Framework/Common/FileManager.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "pch.h"

namespace Ailu
{
    void FileManager::CreateDirectory(const Path &dir_name)
    {
        fs::create_directories(dir_name);
    }

    void FileManager::DeleteDirectory(const Path &dir_name)
    {
        try
        {
            fs::remove_all(dir_name);
        }
        catch (const std::exception &e)
        {
            LOG_WARNING(e.what());
        }
    }

    void FileManager::RenameDirectory(const Path &old_name, const Path &new_name)
    {
        fs::rename(fs::path(old_name), fs::path(new_name));
    }

    bool FileManager::CopyFile(const Path &src_file, const Path &dest_file)
    {
        if (src_file == dest_file)
            return true;
        try
        {
            if (!Exist(src_file))
            {
                LOG_ERROR(L"CopyFile: Path {} not exist on the disk!", src_file.wstring());
                return false;
            }
            fs::copy_file(src_file, dest_file, fs::copy_options::overwrite_existing);
            return true;
        }
        catch (const std::filesystem::filesystem_error &e)
        {
            LOG_ERROR("Failed to copy file: {}", e.what());
            return false;
        }
    }

    bool FileManager::CopyDirectory(const Path &src_file, const Path &dest_file, bool recursive)
    {
        if (src_file == dest_file)
            return true;
        try
        {
            if (!Exist(src_file))
            {
                LOG_ERROR(L"CopyDirectory: Path {} not exist on the disk!", src_file.wstring());
                return false;
            }
            auto flag = fs::copy_options::overwrite_existing;
            if (recursive)
            {
                flag |= fs::copy_options::recursive;
            }
            fs::copy(src_file, dest_file, flag);
            return true;
        }
        catch (const std::filesystem::filesystem_error &e)
        {
            LOG_ERROR("Failed to copy file: {}", e.what());
            return false;
        }
    }

    bool FileManager::Exist(const Path &path)
    {
        return fs::exists(path);
    }

    void FileManager::BackToParent()
    {
        auto parent = s_cur_path.parent_path();
        if (parent.string().find("Res") != std::string::npos)
        {
            s_cur_path = parent;
            SetCurPath(s_cur_path);
        }
    }
    void FileManager::SetCurPath(const Path &path)
    {
        s_cur_path = path;
    }

    bool FileManager::CreateFile(const Path &sys_path, bool override)
    {
        fs::path p(sys_path);
        if (fs::exists(p) && !override)
        {
            LOG_WARNING(L"CreateFile: File {} already exist!", sys_path.wstring());
            return false;
        }
        if (!p.parent_path().empty() && !fs::exists(p.parent_path()))
        {
            CreateDirectory(p.parent_path());
        }
        std::ofstream out_file(sys_path, std::ios::binary | std::ios::trunc);
        AL_ASSERT(out_file.is_open());
        out_file.close();
        return true;
    }

    bool FileManager::WriteFile(const Path &sys_path, bool append, const String &data)
    {
        fs::path p(sys_path);
        if (!fs::exists(p))
        {
            if (!p.parent_path().empty() && !fs::exists(p.parent_path()))
            {
                CreateDirectory(p.parent_path());
            }
        }
        std::ofstream out_asset_file(sys_path, append ? std::ios::app : std::ios::trunc);
        if (!out_asset_file.is_open())
        {
            if (out_asset_file.fail())
            {
                std::cerr << "Failed to open file: Format error or file doesn't exist" << std::endl;
            }
            else if (out_asset_file.bad())
            {
                std::cerr << "Failed to open file: Unrecoverable error occurred" << std::endl;
            }
            else
            {
                std::cerr << "Failed to open file: Unknown reason" << std::endl;
            }
        }
        out_asset_file << data;
        out_asset_file.close();
        return true;
    }

    bool FileManager::WriteFile(const Path &sys_path, bool append, const u8 *data, u64 data_size)
    {
        fs::path p(sys_path);
        if (!fs::exists(p))
        {
            if (!p.parent_path().empty() && !fs::exists(p.parent_path()))
            {
                CreateDirectory(p.parent_path());
            }
        }
        auto flag = std::ios::trunc | std::ios::binary;
        std::ofstream out_asset_file(sys_path, append ? flag | std::ios::app : flag);
        out_asset_file.write(reinterpret_cast<const char *>(data), data_size);
        out_asset_file.close();
        return true;
    }

    bool FileManager::ReadFile(const Path &sys_path, String &data)
    {
        fs::path p(sys_path);
        if (!fs::exists(p))
        {
            LOG_ERROR(L"ReadFile: File {} not exist!", sys_path.wstring());
            return false;
        }
        std::ifstream in_file(sys_path, std::ios::in);
        AL_ASSERT(in_file.is_open());
        String line;
        while (std::getline(in_file, line))
        {
            data += line;
            data += "\n";
        }
        in_file.close();
        return true;
    }

    bool FileManager::ReadFile(const Path &sys_path, std::stringstream &ss)
    {
        fs::path p(sys_path);
        if (!fs::exists(p))
        {
            LOG_ERROR(L"ReadFile: File {} not exist!", sys_path.wstring());
            return false;
        }
        std::ifstream in_file(sys_path, std::ios::in);
        AL_ASSERT(in_file.is_open());
        ss << in_file.rdbuf();
        in_file.close();
        return true;
    }

    bool FileManager::ReadFile(const Path &sys_path, u8 *data, u64 data_start, u64 data_size)
    {
        fs::path p(sys_path);
        if (!fs::exists(p))
        {
            LOG_ERROR(L"ReadFile: File {} not exist!", sys_path.wstring());
            return false;
        }
        std::ifstream in_file(sys_path, std::ios::binary);
        AL_ASSERT(in_file.is_open());
        in_file.seekg(data_start, std::ios::end);
        auto file_size = in_file.tellg();
        in_file.seekg(data_start, std::ios::beg);
        in_file.read(reinterpret_cast<char *>(data), data_size == -1 ? (u64) file_size : data_size);
        if (in_file.fail())
        {
            LOG_ERROR(L"Failed to read file {} at position {}!", sys_path.wstring(), data_start);
            in_file.close();
            return false;
        }
        in_file.close();
        return true;
    }

    std::tuple<u8 *, u64> FileManager::ReadFile(const Path &sys_path, u64 data_start, u64 data_size)
    {
        fs::path p(sys_path);
        u64 file_byte_size = -1;
        if (!fs::exists(p))
        {
            LOG_ERROR(L"ReadFile: File {} not exist!", sys_path.wstring());
            return std::tuple<u8 *, u64>(nullptr, -1);
        }
        std::ifstream in_file(sys_path, std::ios::binary);
        AL_ASSERT(in_file.is_open());
        in_file.seekg(data_start, std::ios::end);
        file_byte_size = (u64) in_file.tellg();
        in_file.seekg(data_start, std::ios::beg);
        data_size = data_size == -1 ? file_byte_size : data_size;
        u8 *read_data = AL_ALLOC_TAG(EMemoryTag::kTemporary, u8, data_size);
        in_file.read(reinterpret_cast<char *>(read_data), data_size);
        in_file.close();
        if (in_file.fail())
        {
            LOG_ERROR(L"Failed to read file {} at position {}!", sys_path.wstring(), data_start);
            AL_FREE(read_data);
            return std::tuple<u8 *, u64>(nullptr, -1);
        }
        return std::tuple<u8 *, u64>(read_data, file_byte_size);
    }

    bool FileManager::IsFileNewer(const Path &a, const Path &b)
    {
        try
        {
            // 获取两个文件的最后修改时间
            auto file1_time = fs::last_write_time(a);
            auto file2_time = fs::last_write_time(b);

            // 返回第一个文件是否比第二个文件更新
            return file1_time > file2_time;
        }
        catch (const fs::filesystem_error &e)
        {
            std::cerr << "Error accessing file: " << e.what() << std::endl;
            return false;// 如果有任何文件无法访问，返回false
        }
    }

}// namespace Ailu
