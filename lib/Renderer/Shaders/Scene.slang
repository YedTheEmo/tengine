struct Globals {
  column_major float4x4 ViewProjection;
  column_major float4x4 InverseViewProjection;
  float4 Camera;
  float4 LightDirection;
  float4 LightColor;
  float4 Bands[3];
  float4 Parameters;
  float4 OutlineColor;
  uint4 Info;
};

struct Record {
  column_major float4x4 Model;
  column_major float4x4 NormalMatrix;
  float4 Tint;
  float4 UVRect;
  float4 LightingNormal;
  uint4 Flags;
};

[[vk::binding(0, 0)]] ConstantBuffer<Globals> Scene;
[[vk::binding(1, 0)]] StructuredBuffer<Record> Draws;
