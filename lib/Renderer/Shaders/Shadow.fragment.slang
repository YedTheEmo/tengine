#include "Scene.slang"
[[vk::binding(0, 1)]] Texture2D<float4> Image;
[[vk::binding(1, 1)]] SamplerState ImageSampler;

void main([[vk::location(0)]] float2 UV : TEXCOORD0,
          [[vk::location(1)]] nointerpolation uint Index : TEXCOORD1) {
  Record D = Draws[Index];
  if (D.Flags.w != 0) {
    float4 Base = Image.Sample(ImageSampler, UV) * D.Tint;
    if (Base.a <= 0 || Base.a < D.LightingNormal.w)
      discard;
  }
}
