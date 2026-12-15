#include "Scene.slang"
[[vk::binding(0, 1)]] Texture2D<float4> Colors;
[[vk::binding(1, 1)]] Texture2D<float4> Normals;
[[vk::binding(2, 1)]] Texture2D<uint> Groups;
[[vk::binding(3, 1)]] Texture2D<float> Depths;

float3 worldAt(int2 P, float Depth) {
  // Reconstruct world position from pixel-center coordinates and depth.
  float2 XY = (float2(P) + 0.5) / float2(Scene.Info.xy) * 2 - 1;
  float4 W = mul(Scene.InverseViewProjection, float4(XY, Depth, 1));
  return W.xyz / W.w;
}

float4 main(float4 Position : SV_Position) : SV_Target {
  int2 P = int2(Position.xy);
  uint Group = Groups.Load(int3(P, 0));
  if (Group == 0)
    discard;
  float4 Base = Colors.Load(int3(P, 0));
  float4 Normal = Normals.Load(int3(P, 0));
  if (Normal.w < 0.5 || Scene.Info.z == 0)
    return Base;
  float Depth = Depths.Load(int3(P, 0));
  float3 World = worldAt(P, Depth);
  float Distance = max(length(World - Scene.Camera.xyz), 0.001);

  bool Edge = false;
  int Width = int(Scene.Info.z);
  for (int Y = -Width; Y <= Width; ++Y) {
    for (int X = -Width; X <= Width; ++X) {
      if (X == 0 && Y == 0)
        continue;
      int2 Q = P + int2(X, Y);
      if (any(Q < 0) || any(Q >= int2(Scene.Info.xy))) {
        Edge = true;
        continue;
      }
      uint Other = Groups.Load(int3(Q, 0));
      if (Other == 0) {
        Edge = true;
        continue;
      }
      float OtherDepth = Depths.Load(int3(Q, 0));

      // Do not draw an outline over a nearer surface.
      if (OtherDepth < Depth - 1e-6)
        continue;
      if (Other != Group) {
        Edge = true;
        continue;
      }
      float3 N = Normals.Load(int3(Q, 0)).xyz;
      if (dot(Normal.xyz, N) < Scene.Parameters.z)
        Edge = true;
      float3 Delta = worldAt(Q, OtherDepth) - World;

      // Scale the depth threshold by camera distance.
      if (abs(dot(Normal.xyz, Delta)) > Scene.Parameters.w * Distance)
        Edge = true;
    }
  }

  if (Edge)
    Base.rgb = lerp(Base.rgb, Scene.OutlineColor.rgb, Scene.OutlineColor.a);
  return Base;
}
