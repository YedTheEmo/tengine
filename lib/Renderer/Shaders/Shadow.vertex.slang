#include "Scene.slang"

struct PushData {
  uint Index;
};

[[vk::push_constant]] ConstantBuffer<PushData> Push;

struct Output {
  float4 Position : SV_Position;
  [[vk::location(0)]] float2 UV : TEXCOORD0;
  [[vk::location(1)]] nointerpolation uint Index : TEXCOORD1;
};

Output main([[vk::location(0)]] float3 Position, [[vk::location(1)]] float2 UV,
            [[vk::location(2)]] float3 Normal) {
  Record D = Draws[Push.Index];
  float4 World = mul(D.ShadowModel, float4(Position, 1));
  Output O;
  O.Position = mul(Scene.LightViewProjection, World);
  O.UV = D.UVRect.xy + UV * D.UVRect.zw;
  O.Index = Push.Index;
  return O;
}
