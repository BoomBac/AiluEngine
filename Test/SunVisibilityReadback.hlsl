#pragma kernel ReadVisibility

Texture2D<float> _Visibility;
Texture2D<float> _Depth;
RWStructuredBuffer<float> _Result;

[numthreads(1, 1, 1)]
void ReadVisibility(uint3 dispatch_thread_id : SV_DispatchThreadID)
{
    _Result[0] = _Visibility.Load(int3(0, 0, 0));
    _Result[1] = _Depth.Load(int3(0, 0, 0));
    _Result[2] = _Depth.Load(int3(127, 127, 0));
}
