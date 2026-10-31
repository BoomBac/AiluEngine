StructuredBuffer<uint> _Input : register(t0);
RWStructuredBuffer<uint> _Persistent : register(u1);
RWStructuredBuffer<uint> _Output : register(u0);
cbuffer Params : register(b0) { uint _Offset; };
[numthreads(1, 1, 1)]
void Main()
{
    uint value = _Input[0];
    _Output[_Offset] = value;
    _Persistent[0] = value;
}
