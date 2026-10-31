#pragma kernel Fill
#pragma kernel Consume

Texture2D<float4> _Input : register(t0);
RWTexture2D<float4> _Output : register(u0);
cbuffer ComputeCB : register(b0)
{
    uint _Width;
    uint _Height;
    uint _Seed;
    uint _Iteration;
};

[numthreads(8, 8, 1)]
void Fill(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= _Width || id.y >= _Height) return;
    _Output[id.xy] = float4(float(id.x + 1) / 256.0, float(id.y + 1) / 256.0,
                           float((_Seed + _Iteration) % 251) / 256.0, 1.0);
}

[numthreads(8, 8, 1)]
void Consume(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= _Width || id.y >= _Height) return;
    _Output[id.xy] = _Input.Load(int3(id.xy, 0)) * float4(2.0, 3.0, 4.0, 1.0);
}
