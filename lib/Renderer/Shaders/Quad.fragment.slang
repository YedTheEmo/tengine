struct Environment {
  float2 Resolution;
  float RealTime;
  uint FrameIndex;
  float2 Pointer;
  float2 Custom;
};

[[vk::binding(0, 0)]] ConstantBuffer<Environment> Frame;
[[vk::binding(0, 1)]] Texture2D<float4> Image;
[[vk::binding(1, 1)]] SamplerState ImageSampler;

float4 main([[vk::location(0)]] float2 UV : TEXCOORD0,
            [[vk::location(1)]] float4 Tint : TEXCOORD1)
    : SV_Target {
  return Image.Sample(ImageSampler, UV) * Tint;
}
