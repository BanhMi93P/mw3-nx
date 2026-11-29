// Xenos rectangle lists: every three vertices are three corners of a screen
// rectangle and the GPU makes the fourth. The host draws them as triangle lists
// through this shader, which emits each rectangle as a two-triangle strip.
//
// The three corners do not come in a fixed order. N&B's D3D writes its own
// (ClearRects_D3D, 0x821D3D20) as (left, top), (right, top), (right, bottom),
// the right angle at the second; N&B's full-screen passes draw (-1, 1),
// (1, 1), (-1, -1), the right angle at the first. So the shader finds the
// corner whose two edges are perpendicular, and the fourth corner is the one
// across the diagonal from it.
//
// The vertex layout is what XenosRecomp (RENUT_RECOMP) writes for every vertex
// shader and pixel shader: the position, then the 25 interpolators in this
// order, then the point sprite coordinate and size (see point_sprite_gs.hlsl).
// SPIR-V matches stages by location, which follows the order.

struct Vertex
{
    float4 position : SV_Position;
    float4 texcoord[16] : TEXCOORD0;
    float4 color[2] : COLOR0;
    float4 normal[3] : NORMAL0;
    float4 tangent : TANGENT0;
    float4 binormal : BINORMAL0;
    float4 fog : FOG0;  // kameo-nx (2026-11-04): see point_sprite_gs.hlsl
    float4 position2 : POSITION2;  // renut-ultimate: see point_sprite_gs.hlsl
    float2 pointCoord : POINTCOORD;
    float pointSize : POINTSIZE;
    // renut-ultimate (the user clip plane, every vertex shader writes it): passed through, so the GPU clips the sprite with it.
    float clipDistance : SV_ClipDistance0;
};

// a + b - c for one field of the corner across the diagonal a-b from c.
#define MW3_RECT_OPPOSITE(field) \
    (corner == 0 ? input[1].field + input[2].field - input[0].field \
                 : (corner == 1 ? input[2].field + input[0].field - input[1].field \
                                : input[0].field + input[1].field - input[2].field))

float2 ScreenPosition(Vertex v)
{
    return v.position.xy / v.position.w;
}

// How far the corner at p is from a right angle: 0 when its edges to a and b
// are perpendicular; the other two corners of a rectangle are acute.
float Skew(float2 p, float2 a, float2 b)
{
    return abs(dot(a - p, b - p));
}

[maxvertexcount(4)]
void main(triangle Vertex input[3], inout TriangleStream<Vertex> output)
{
    const float2 p0 = ScreenPosition(input[0]);
    const float2 p1 = ScreenPosition(input[1]);
    const float2 p2 = ScreenPosition(input[2]);
    const float s0 = Skew(p0, p1, p2);
    const float s1 = Skew(p1, p2, p0);
    const float s2 = Skew(p2, p0, p1);
    uint corner = 0;
    if (s1 < s0 && s1 <= s2)
        corner = 1;
    else if (s2 < s0 && s2 < s1)
        corner = 2;

    // Starting the strip from the right angle, in the given cyclic order,
    // keeps the winding of the three given vertices for both triangles.
    // Port 164 / MW3-nx: emit the three input corners inside a [loop] with constant
    // vertex copies and compute the 4th corner field-by-field afterwards so DXC/SPIRV-Cross
    // do not hoist all 3 Vertex structs simultaneously (which overflowed uam RA at -4
    // once POSITION2 + SV_ClipDistance0 were added; compiles with ~158 GPRs and 0 scratch).
    [loop] for (uint k = 0; k < 3; ++k)
    {
        uint idx = corner + k;
        if (idx >= 3)
            idx -= 3;
        Vertex v;
        if (idx == 0)
            v = input[0];
        else if (idx == 1)
            v = input[1];
        else
            v = input[2];
        output.Append(v);
    }

    Vertex d;
    d.position = MW3_RECT_OPPOSITE(position);
    [unroll] for (uint i = 0; i < 16; ++i)
        d.texcoord[i] = MW3_RECT_OPPOSITE(texcoord[i]);
    [unroll] for (uint j = 0; j < 2; ++j)
        d.color[j] = MW3_RECT_OPPOSITE(color[j]);
    [unroll] for (uint n = 0; n < 3; ++n)
        d.normal[n] = MW3_RECT_OPPOSITE(normal[n]);
    d.tangent = MW3_RECT_OPPOSITE(tangent);
    d.binormal = MW3_RECT_OPPOSITE(binormal);
    d.fog = MW3_RECT_OPPOSITE(fog);
    d.position2 = MW3_RECT_OPPOSITE(position2);
    d.pointCoord = MW3_RECT_OPPOSITE(pointCoord);
    d.pointSize = MW3_RECT_OPPOSITE(pointSize);
    d.clipDistance = MW3_RECT_OPPOSITE(clipDistance);  // renut-ultimate
    output.Append(d);
}
