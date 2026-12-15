struct Output {
  float4 Position : SV_Position;
  [[vk::location(0)]] float2 UV : TEXCOORD0;
  [[vk::location(1)]] float4 Tint : TEXCOORD1;
};

Output main([[vk::location(0)]] float2 Position, [[vk::location(1)]] float2 UV,
            [[vk::location(2)]] float4 Tint) {
  Output O;
  O.Position = float4(Position, 0, 1);
  O.UV = UV;
  O.Tint = Tint;
  return O;
}
