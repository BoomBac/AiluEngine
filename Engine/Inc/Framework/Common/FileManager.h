#pragma once
#ifndef __FILEMGR_H__
#define __FILEMGR_H__
#include "Framework/Common/Path.h"
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/String.h"

namespace Ailu
{
#undef CreateDirectory
#undef CopyFile
#undef CreateFile
    namespace fs = std::filesystem;
    class AILU_API FileManager
    {
    public:
        static void CreateDirectory(const Path &dir_name);
        static void DeleteDirectory(const Path &dir_name);
        static void RenameDirectory(const Path &old_name, const Path &new_name);
        static bool CopyFile(const Path &src_file, const Path &dest_file);
        static bool CopyDirectory(const Path &src_file, const Path &dest_file, bool recursive = true);
        static bool Exist(const Path &path);
        static void BackToParent();
        //系统路径 aa/bb
        static const fs::path &GetCurSysPath() { return s_cur_path; }
        static void SetCurPath(const fs::path &path);
        //return if a is newer than b
        static bool IsFileNewer(const Path &a, const Path &b);
        static bool CreateFile(const Path &sys_path, bool override = true);
        static bool WriteFile(const Path &sys_path, bool append, const String &data);
        static bool WriteFile(const Path &sys_path, bool append, const u8 *data, u64 data_size);
        static bool ReadFile(const Path &sys_path, String &data);
        static bool ReadFile(const Path &sys_path, std::stringstream& ss);
        static bool ReadFile(const Path &sys_path, u8 *data, u64 data_start = 0u, u64 data_size = -1);
        //使用结束后记得销毁
        static std::tuple<u8 *, u64> ReadFile(const Path &sys_path, u64 data_start = 0u, u64 data_size = -1);
        //-------------------------static end-----------------------------
    public:
    private:
        inline static fs::path s_cur_path;
    };
}// namespace Ailu


#endif// !FILEMGR_H__
