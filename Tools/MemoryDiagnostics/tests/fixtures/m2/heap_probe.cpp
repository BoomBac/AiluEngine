#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <vector>

static volatile void* g_sink = nullptr;

__declspec(noinline) void* AllocateRetainedVirtual64M(HANDLE heap)
{
    void* p = HeapAlloc(heap, 0, 64ULL * 1024ULL * 1024ULL);
    if (p)
    {
        static_cast<unsigned char*>(p)[0] = 0x5A;
    }
    g_sink = p;
    return p;
}

__declspec(noinline) void* AllocateRetainedMedium(HANDLE heap)
{
    void* p = HeapAlloc(heap, 0, 0x2345);
    g_sink = p;
    return p;
}

__declspec(noinline) void AllocateRetainedLfh(HANDLE heap, std::vector<void*>& out)
{
    for (int i = 0; i < 40; ++i)
    {
        void* p = HeapAlloc(heap, 0, 0x51);
        out.push_back(p);
    }
}

__declspec(noinline) void AllocateAndFreeTemp(HANDLE heap)
{
    void* p = HeapAlloc(heap, 0, 0x111111);
    g_sink = p;
    HeapFree(heap, 0, p);
}

__declspec(noinline) void* AllocateAndRealloc(HANDLE heap)
{
    void* p = HeapAlloc(heap, 0, 0x4000);
    p = HeapReAlloc(heap, 0, p, 0x8800);
    g_sink = p;
    return p;
}

__declspec(noinline) void* ReuseOldOwner(HANDLE heap)
{
    void* p = HeapAlloc(heap, 0, 0x12000);
    g_sink = p;
    return p;
}

__declspec(noinline) void* ReuseNewOwner(HANDLE heap)
{
    void* p = HeapAlloc(heap, 0, 0x12000);
    g_sink = p;
    return p;
}

__declspec(noinline) void* TestAddressReuse(HANDLE heap)
{
    void* old_ptr = ReuseOldOwner(heap);
    HeapFree(heap, 0, old_ptr);
    return ReuseNewOwner(heap);
}

__declspec(noinline) void* RecursiveAlloc(HANDLE heap, int depth)
{
    if (depth > 0)
    {
        return RecursiveAlloc(heap, depth - 1);
    }
    void* p = HeapAlloc(heap, 0, 0x30000);
    g_sink = p;
    return p;
}

__declspec(noinline) void* AllocateSecondaryHeap(HANDLE secondary_heap)
{
    void* p = HeapAlloc(secondary_heap, 0, 0x55555);
    g_sink = p;
    return p;
}

int main(int argc, char** argv)
{
    HANDLE default_heap = GetProcessHeap();
    HANDLE secondary_heap = HeapCreate(0, 0, 0);

    std::vector<void*> retained;
    retained.push_back(AllocateRetainedVirtual64M(default_heap));
    retained.push_back(AllocateRetainedMedium(default_heap));
    AllocateRetainedLfh(default_heap, retained);
    AllocateAndFreeTemp(default_heap);
    retained.push_back(AllocateAndRealloc(default_heap));
    retained.push_back(TestAddressReuse(default_heap));
    retained.push_back(RecursiveAlloc(default_heap, 4));
    retained.push_back(AllocateSecondaryHeap(secondary_heap));

    if (argc > 1)
    {
        FILE* f = nullptr;
        if (fopen_s(&f, argv[1], "w") == 0 && f)
        {
            std::fprintf(f, "ready pid=%lu default_heap=%p secondary_heap=%p\n",
                         static_cast<unsigned long>(GetCurrentProcessId()), default_heap, secondary_heap);
            std::fclose(f);
        }
    }

    // Stay alive until terminated by the test runner or timeout.
    Sleep(60000);
    (void)retained;
    return 0;
}
