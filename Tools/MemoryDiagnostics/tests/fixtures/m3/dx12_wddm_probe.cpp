#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <cstdio>

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

static ID3D12Resource* g_upload_buf = nullptr;
static ID3D12Resource* g_default_tex = nullptr;
static void* g_mapped_ptr = nullptr;

__declspec(noinline) HRESULT CreateUploadBufferAndMap(ID3D12Device* device)
{
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = 8ULL * 1024ULL * 1024ULL;
    desc.Height = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    HRESULT hr = device->CreateCommittedResource(
        &heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&g_upload_buf));
    if (SUCCEEDED(hr) && g_upload_buf)
    {
        D3D12_RANGE range{0, 0};
        hr = g_upload_buf->Map(0, &range, &g_mapped_ptr);
        if (SUCCEEDED(hr) && g_mapped_ptr)
        {
            static_cast<unsigned char*>(g_mapped_ptr)[0] = 0x7A;
        }
    }
    return hr;
}

__declspec(noinline) HRESULT CreateDefaultTexture(ID3D12Device* device)
{
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = 2048;
    desc.Height = 2048;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    return device->CreateCommittedResource(
        &heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&g_default_tex));
}

int main(int argc, char** argv)
{
    IDXGIFactory4* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
    {
        return 2;
    }
    IDXGIAdapter1* adapter = nullptr;
    ID3D12Device* device = nullptr;
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i)
    {
        DXGI_ADAPTER_DESC1 desc{};
        adapter->GetDesc1(&desc);
        if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0)
        {
            if (SUCCEEDED(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))))
            {
                break;
            }
        }
        adapter->Release();
        adapter = nullptr;
    }
    if (!device)
    {
        factory->Release();
        return 3;
    }

    HRESULT hr1 = CreateUploadBufferAndMap(device);
    HRESULT hr2 = CreateDefaultTexture(device);

    if (argc > 1)
    {
        FILE* f = nullptr;
        if (fopen_s(&f, argv[1], "w") == 0 && f)
        {
            std::fprintf(f, "ready pid=%lu hr1=0x%lx hr2=0x%lx mapped=%p\n",
                         static_cast<unsigned long>(GetCurrentProcessId()),
                         static_cast<unsigned long>(hr1),
                         static_cast<unsigned long>(hr2),
                         g_mapped_ptr);
            std::fclose(f);
        }
    }

    Sleep(60000);
    return 0;
}
