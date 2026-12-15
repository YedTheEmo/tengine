#include "Scene.slang"

struct PushData {
  uint Index;
};

[[vk::push_constant]] ConstantBuffer<PushData> Push;

float4 main([[vk::location(0)]] float3 Position, [[vk::location(1)]] float2 UV,
            [[vk::location(2)]] float3 Normal) : SV_Position {
  Record D = Draws[Push.Index];
  float4 World = mul(D.Model, float4(Position, 1));
  return mul(Scene.LightViewProjection, World);
}
