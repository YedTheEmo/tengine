#include "Scene.slang"

struct PushData {
  uint Index;
  uint ShadowIndex;
};

[[vk::push_constant]] ConstantBuffer<PushData> Push;

struct Output {
  float4 Position : SV_Position;
  [[vk::location(0)]] float2 UV : TEXCOORD0;
  [[vk::location(1)]] float3 Normal : TEXCOORD1;
  [[vk::location(2)]] float3 World : TEXCOORD2;
  [[vk::location(3)]] nointerpolation uint Index : TEXCOORD3;
};

Output main([[vk::location(0)]] float3 Position, [[vk::location(1)]] float2 UV,
            [[vk::location(2)]] float3 Normal) {
  Record D = Draws[Push.Index];
  float4 World = mul(D.Model, float4(Position, 1));
  Output O;
  O.Position = mul(Scene.ViewProjection, World);
  O.World = World.xyz;

  // Sprites use their authored lighting normal instead of the billboard normal.
  O.Normal = D.Flags.w != 0 ? D.LightingNormal.xyz
                            : mul(D.NormalMatrix, float4(Normal, 0)).xyz;
  O.UV = D.UVRect.xy + UV * D.UVRect.zw;
  O.Index = Push.Index;
  return O;
}
