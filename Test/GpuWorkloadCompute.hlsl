#pragma kernel Scale
#pragma kernel Graph0
#pragma kernel Graph1
#pragma kernel Graph2
#pragma kernel Graph3
#pragma kernel Graph4

Texture2D<float4> _Input0 : register(t0);
Texture2D<float4> _Input1 : register(t1);
Texture2D<float4> _Input2 : register(t2);
Texture2D<float4> _Input3 : register(t3);
RWTexture2D<float4> _Output : register(u0);
cbuffer Parameters : register(b0)
{
    uint _Width;
    uint _Height;
    uint _Token;
    uint _Rounds;
};
uint Payload(uint value)
{
    for (uint index = 0; index < _Rounds; ++index) value = (value * 17 + 23) % 251;
    return value;
}
[numthreads(8, 8, 1)]
void Scale(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= _Width || id.y >= _Height) return;
    uint value = Payload((id.x + id.y + _Token) % 251);
    _Output[id.xy] = float4(value, id.x % 251, id.y % 251, 1);
}
void WriteGraph(uint3 id, uint input_count)
{
    if (id.x >= _Width || id.y >= _Height) return;
    uint value = _Token;
    if (input_count > 0) value += uint(_Input0.Load(int3(id.xy, 0)).x);
    if (input_count > 1) value += uint(_Input1.Load(int3(id.xy, 0)).x);
    if (input_count > 2) value += uint(_Input2.Load(int3(id.xy, 0)).x);
    if (input_count > 3) value += uint(_Input3.Load(int3(id.xy, 0)).x);
    _Output[id.xy] = float4(value % 251, id.x % 251, id.y % 251, 1);
}
[numthreads(8, 8, 1)]
void Graph0(uint3 id : SV_DispatchThreadID) { WriteGraph(id, 0); }
[numthreads(8, 8, 1)]
void Graph1(uint3 id : SV_DispatchThreadID) { WriteGraph(id, 1); }
[numthreads(8, 8, 1)]
void Graph2(uint3 id : SV_DispatchThreadID) { WriteGraph(id, 2); }
[numthreads(8, 8, 1)]
void Graph3(uint3 id : SV_DispatchThreadID) { WriteGraph(id, 3); }
[numthreads(8, 8, 1)]
void Graph4(uint3 id : SV_DispatchThreadID) { WriteGraph(id, 4); }
