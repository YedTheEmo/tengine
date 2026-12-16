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

float4 main(float4 Position : SV_Position) : SV_Target {
  float2 UV = Position.xy / max(Frame.Resolution, float2(1, 1));
  return Image.Sample(ImageSampler, UV);
}
