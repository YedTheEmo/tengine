#include "Scene.slang"
[[vk::binding(0, 1)]] Texture2D<float4> Image;
[[vk::binding(1, 1)]] SamplerState ImageSampler;

struct Output {
  float4 Color : SV_Target0;
  float4 NormalMask : SV_Target1;
  uint Group : SV_Target2;
};

Output main([[vk::location(0)]] float2 UV : TEXCOORD0,
            [[vk::location(1)]] float3 Normal : TEXCOORD1,
            [[vk::location(2)]] float3 World : TEXCOORD2,
            [[vk::location(3)]] nointerpolation uint Index : TEXCOORD3) {
  Record D = Draws[Index];
  float4 Base = Image.Sample(ImageSampler, UV) * D.Tint;
  if (D.Flags.w != 0 && (Base.a <= 0 || Base.a < D.LightingNormal.w))
    discard;
  float3 N = dot(Normal, Normal) > 1e-20 ? normalize(Normal) : float3(0, 1, 0);
  if (D.Flags.w == 0 && dot(N, Scene.Camera.xyz - World) < 0)
    N = -N;

  // Quantize directional lighting into three cel bands.
  if (D.Flags.y == 0) {
    float Amount = saturate(dot(N, Scene.LightDirection.xyz));
    uint Band =
        Amount < Scene.Parameters.x ? 0 : (Amount < Scene.Parameters.y ? 1 : 2);
    Base.rgb *= Scene.Bands[Band].rgb * Scene.LightColor.rgb;
  }

  Output O;
  O.Color = float4(Base.rgb, 1);
  O.NormalMask = float4(N, D.Flags.z != 0 ? 1 : 0);
  O.Group = D.Flags.x;
  return O;
}
