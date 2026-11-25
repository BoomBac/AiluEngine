#include <windows.h>
#include <cstdio>
#include <cstring>

static volatile unsigned char g_sink = 0;

__declspec(noinline) void* ReserveAndCommitTouched()
{
    // Reserve 4 MiB, commit 1 MiB and touch every page; keep 3 MiB reserved-only.
    void* base = VirtualAlloc(nullptr, 4ULL * 1024ULL * 1024ULL, MEM_RESERVE, PAGE_READWRITE);
    if (base)
    {
        void* committed = VirtualAlloc(base, 1ULL * 1024ULL * 1024ULL, MEM_COMMIT, PAGE_READWRITE);
        if (committed)
        {
            auto* bytes = static_cast<volatile unsigned char*>(committed);
            for (SIZE_T off = 0; off < 1024ULL * 1024ULL; off += 4096)
            {
                bytes[off] = 0x3C;
            }
            g_sink = bytes[0];
        }
    }
    return base;
}

__declspec(noinline) void* ReserveAndCommitUntouched()
{
    // Commit 2 MiB without touching pages -> non-resident commit (WS = 0).
    return VirtualAlloc(nullptr, 2ULL * 1024ULL * 1024ULL, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
}

__declspec(noinline) void* AllocateOldAndFree()
{
    void* p = VirtualAlloc(nullptr, 512ULL * 1024ULL, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (p)
    {
        static_cast<volatile unsigned char*>(p)[0] = 0x11;
    }
    return p;
}

__declspec(noinline) void* ReuseVirtualAlloc(void* hint)
{
    void* p = VirtualAlloc(hint, 512ULL * 1024ULL, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!p)
    {
        p = VirtualAlloc(nullptr, 512ULL * 1024ULL, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    }
    if (p)
    {
        static_cast<volatile unsigned char*>(p)[0] = 0x22;
    }
    return p;
}

__declspec(noinline) void* PartialDecommitTarget()
{
    void* base = VirtualAlloc(nullptr, 1024ULL * 1024ULL, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (base)
    {
        auto* bytes = static_cast<volatile unsigned char*>(base);
        bytes[0] = 0x44;
        // Decommit the upper 512 KiB, leaving 512 KiB committed and 512 KiB reserved-only.
        VirtualFree(static_cast<unsigned char*>(base) + 512ULL * 1024ULL, 512ULL * 1024ULL, MEM_DECOMMIT);
    }
    return base;
}

int main(int argc, char** argv)
{
    void* touched = ReserveAndCommitTouched();
    void* untouched = ReserveAndCommitUntouched();
    void* old_block = AllocateOldAndFree();
    if (old_block)
    {
        VirtualFree(old_block, 0, MEM_RELEASE);
    }
    void* reused = ReuseVirtualAlloc(old_block);
    void* partial = PartialDecommitTarget();

    if (argc > 1)
    {
        FILE* f = nullptr;
        if (fopen_s(&f, argv[1], "w") == 0 && f)
        {
            std::fprintf(
                f,
                "ready pid=%lu touched=%p untouched=%p reused=%p partial=%p\n",
                static_cast<unsigned long>(GetCurrentProcessId()),
                touched,
                untouched,
                reused,
                partial);
            std::fclose(f);
        }
    }

    Sleep(60000);
    return 0;
}
