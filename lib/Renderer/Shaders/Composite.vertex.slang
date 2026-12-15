float4 main(uint Index : SV_VertexID) : SV_Position {
  // Cover the screen with one triangle generated from the vertex ID.
  float2 P = float2((Index << 1) & 2, Index & 2);
  return float4(P * 2 - 1, 0, 1);
}
