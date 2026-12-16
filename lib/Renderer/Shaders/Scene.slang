struct Globals {
  column_major float4x4 ViewProjection;
  column_major float4x4 InverseViewProjection;
  column_major float4x4 LightViewProjection;
  float4 Camera;
  float4 LightDirection;
  float4 LightColor;
  float4 AmbientColor;
  float4 Bands[3];
  float4 Parameters;
  float4 OutlineColor;
  float4 Shadow;
  float4 SkyTop;
  float4 SkyHorizon;
  float4 SkyBottom;
  float4 FogColor;
  float4 FogDistance;
  uint4 Info;
  uint4 SkyInfo;
};

struct PointLightRecord {
  float4 PositionRadius;
  float4 ColorIntensity;
};

struct SpotLightRecord {
  float4 PositionRange;
  float4 DirectionInnerCos;
  float4 ColorIntensity;
  float4 Cone;
};

struct Record {
  column_major float4x4 Model;
  column_major float4x4 ShadowModel;
  column_major float4x4 NormalMatrix;
  float4 Tint;
  float4 UVRect;
  float4 LightingNormal;
  uint4 Flags;
};

[[vk::binding(0, 0)]] ConstantBuffer<Globals> Scene;
[[vk::binding(1, 0)]] StructuredBuffer<Record> Draws;
[[vk::binding(2, 0)]] StructuredBuffer<PointLightRecord> PointLights;
[[vk::binding(3, 0)]] Texture2D<float> ShadowMap;
[[vk::binding(4, 0)]] SamplerState ShadowSampler;
[[vk::binding(5, 0)]] StructuredBuffer<SpotLightRecord> SpotLights;
