float4 main(uint Index : SV_VertexID) : SV_Position {
  float2 P = float2((Index << 1) & 2, Index & 2);
  return float4(P * 2 - 1, 0, 1);
}
