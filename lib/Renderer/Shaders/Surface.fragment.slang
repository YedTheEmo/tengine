#include "Scene.slang"
[[vk::binding(0, 1)]] Texture2D<float4> Image;
[[vk::binding(1, 1)]] SamplerState ImageSampler;

struct Output {
  float4 Color : SV_Target0;
  float4 NormalMask : SV_Target1;
  uint Group : SV_Target2;
};

float shadowFactor(float3 World, float3 N) {
  float4 LightClip = mul(Scene.LightViewProjection, float4(World, 1));
  float3 NDC = LightClip.xyz / LightClip.w;
  float2 UV = NDC.xy * 0.5 + 0.5;
  if (UV.x < 0 || UV.x > 1 || UV.y < 0 || UV.y > 1 || NDC.z < 0 || NDC.z > 1)
    return 1.0;
  float Bias =
      max(0.0005, 0.002 * (1.0 - saturate(dot(N, Scene.LightDirection.xyz))));
  float Texel = 1.0 / max(Scene.Shadow.z, 1.0);
  float Lit = 0.0;
  for (int Y = -1; Y <= 1; ++Y) {
    for (int X = -1; X <= 1; ++X) {
      float Depth = ShadowMap.Sample(ShadowSampler, UV + float2(X, Y) * Texel);
      Lit += (NDC.z - Bias <= Depth) ? 1.0 : 0.0;
    }
  }
  Lit /= 9.0;
  return lerp(Scene.Shadow.x, 1.0, Lit);
}

float3 pointLighting(float3 World, float3 N) {
  float3 Sum = float3(0, 0, 0);
  uint Count = uint(Scene.Shadow.w);
  for (uint I = 0; I < Count; ++I) {
    PointLightRecord Light = PointLights[I];
    float3 ToLight = Light.PositionRadius.xyz - World;
    float Dist = length(ToLight);
    float Radius = Light.PositionRadius.w;
    if (Dist >= Radius || Dist <= 1e-6)
      continue;
    float Amount = saturate(dot(N, ToLight / Dist));
    uint Band =
        Amount < Scene.Parameters.x ? 0 : (Amount < Scene.Parameters.y ? 1 : 2);
    float Falloff = 1.0 - Dist / Radius;
    Falloff *= Falloff;
    Sum += Light.ColorIntensity.rgb *
           (Light.ColorIntensity.w * Falloff * Scene.Bands[Band].rgb);
  }
  return Sum;
}

float3 spotLighting(float3 World, float3 N) {
  float3 Sum = float3(0, 0, 0);
  uint Count = Scene.Info.w;
  for (uint I = 0; I < Count; ++I) {
    SpotLightRecord Light = SpotLights[I];
    float3 ToLight = Light.PositionRange.xyz - World;
    float Dist = length(ToLight);
    float Range = Light.PositionRange.w;
    if (Dist >= Range || Dist <= 1e-6)
      continue;
    float3 LightDir = ToLight / Dist;
    float CosTheta = dot(-LightDir, Light.DirectionInnerCos.xyz);
    float InnerCos = Light.DirectionInnerCos.w;
    float OuterCos = Light.Cone.x;
    float Cone = (InnerCos <= OuterCos + 1e-5)
                     ? step(OuterCos, CosTheta)
                     : smoothstep(OuterCos, InnerCos, CosTheta);
    if (Cone <= 0.0)
      continue;
    float Amount = saturate(dot(N, LightDir));
    uint Band =
        Amount < Scene.Parameters.x ? 0 : (Amount < Scene.Parameters.y ? 1 : 2);
    float Falloff = 1.0 - Dist / Range;
    Falloff *= Falloff;
    Sum += Light.ColorIntensity.rgb *
           (Light.ColorIntensity.w * Falloff * Cone * Scene.Bands[Band].rgb);
  }
  return Sum;
}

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
    float Visibility = shadowFactor(World, N);
    float3 Lit = Scene.AmbientColor.rgb +
                 Scene.Bands[Band].rgb * Scene.LightColor.rgb * Visibility +
                 pointLighting(World, N) + spotLighting(World, N);
    Base.rgb *= Lit;
  }

  float DistFog = 0.0;
  if (Scene.FogDistance.y > Scene.FogDistance.x) {
    float Dist = length(World - Scene.Camera.xyz);
    DistFog = saturate((Dist - Scene.FogDistance.x) /
                       (Scene.FogDistance.y - Scene.FogDistance.x));
  }
  float HeightFog = 0.0;
  if (Scene.FogColor.w > 0.0 && Scene.FogDistance.w > Scene.FogDistance.z) {
    HeightFog = saturate((Scene.FogDistance.w - World.y) /
                         (Scene.FogDistance.w - Scene.FogDistance.z)) *
                Scene.FogColor.w;
  }
  float FogFactor = saturate(max(DistFog, HeightFog));
  Base.rgb = lerp(Base.rgb, Scene.FogColor.rgb, FogFactor);

  Output O;
  O.Color = float4(Base.rgb, 1);
  O.NormalMask = float4(N, D.Flags.z != 0 ? 1 : 0);
  O.Group = D.Flags.x;
  return O;
}
