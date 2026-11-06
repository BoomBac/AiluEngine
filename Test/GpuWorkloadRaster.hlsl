//info begin
//pass begin::
//name: Opaque
//vert: VSMain
//pixel: PSMain
//Cull: Off
//Blend: One,Zero
//ZTest: Always
//ZWrite: Off
//pass end::
//pass begin::
//name: Alternate
//vert: VSAlternate
//pixel: PSMain
//Cull: Back
//Blend: One,Zero
//ZTest: Always
//ZWrite: Off
//pass end::
//info end

cbuffer CBufferPerMaterialData : register(b1)
{
    float _Token;
    float _MaterialId;
};
float4 VSMain(uint vertex_id : SV_VertexID) : SV_POSITION
{
    const float2 vertices[3] = {float2(-1, -1), float2(-1, 3), float2(3, -1)};
    return float4(vertices[vertex_id], 0, 1);
}
float4 PSMain(float4 position : SV_POSITION) : SV_TARGET
{
    return float4(_Token, _MaterialId, .625, 1);
}
float4 VSAlternate(uint vertex_id : SV_VertexID) : SV_POSITION
{
    float4 position = VSMain(vertex_id);
    position.z = .5;
    return position;
}
