#include "Scene.slang"

struct Environment {
  float2 Resolution;
  float RealTime;
  uint FrameIndex;
  float2 Pointer;
  float2 Custom;
};

[[vk::binding(1, 0)]] ConstantBuffer<Environment> Frame;
[[vk::binding(0, 1)]] Texture2D<float4> Image;
[[vk::binding(1, 1)]] SamplerState ImageSampler;

float3 worldAt(int2 P, float Depth) {
  float2 XY = (float2(P) + 0.5) / float2(Scene.Info.xy) * 2 - 1;
  float4 W = mul(Scene.InverseViewProjection, float4(XY, Depth, 1));
  return W.xyz / W.w;
}

float4 main(float4 Position : SV_Position) : SV_Target {
  int2 P = int2(Position.xy);
  float3 Dir = normalize(worldAt(P, 1.0) - Scene.Camera.xyz);
  if (Scene.SkyInfo.x == 1) {
    float3 Color = Dir.y >= 0
                       ? lerp(Scene.SkyHorizon.rgb, Scene.SkyTop.rgb,
                              saturate(Dir.y))
                       : lerp(Scene.SkyHorizon.rgb, Scene.SkyBottom.rgb,
                              saturate(-Dir.y));
    return float4(Color, 1);
  }
  if (Scene.SkyInfo.y == 1) {
    float2 UV = Position.xy / max(float2(Scene.Info.xy), float2(1, 1));
    return Image.Sample(ImageSampler, UV);
  }
  float U = atan2(Dir.z, Dir.x) / 6.2831853 + 0.5;
  float V = acos(clamp(Dir.y, -1.0, 1.0)) / 3.14159265;
  return Image.Sample(ImageSampler, float2(U, V));
}
