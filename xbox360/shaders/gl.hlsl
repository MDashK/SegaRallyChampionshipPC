// gl.hlsl - the shaders behind xbox360/gl_d3d9.cpp (the GL 1.x subset of
// runtime/render.c on the Xbox 360, which has no fixed-function pipeline).
//
// Positions arrive in GL clip space (render.c already multiplied by w);
// D3D's depth range is [0, w] instead of GL's [-w, w].  Fog is in the vertex
// colours (render.c), alpha test is a render state, so the pixel shaders
// cover glTexEnv: no texture, texture x colour (GL_MODULATE), texture alone
// (GL_REPLACE), GL_DECAL and render.c's one GL_COMBINE.

struct VSIn  { float4 pos : POSITION; float2 uv : TEXCOORD0; float4 col : COLOR0; };
struct VSOut { float4 pos : POSITION; float2 uv : TEXCOORD0; float4 col : COLOR0; };

VSOut mainVS(VSIn i)
{
    VSOut o;
    o.pos = i.pos;
    o.pos.z = (i.pos.z + i.pos.w) * 0.5;
    o.uv = i.uv;
    o.col = i.col;
    return o;
}

sampler2D tex0 : register(s0);

float4 psColor(VSOut i) : COLOR { return i.col; }
float4 psModulate(VSOut i) : COLOR { return tex2D(tex0, i.uv) * i.col; }
float4 psReplace(VSOut i) : COLOR { return tex2D(tex0, i.uv); }
// GL_DECAL: the texture over the vertex colour by its alpha, the vertex alpha
float4 psDecal(VSOut i) : COLOR { float4 t = tex2D(tex0, i.uv); return float4(lerp(i.col.rgb, t.rgb, t.a), i.col.a); }
// GL_COMBINE as render.c sets it (D3D MODULATE of a texture with alpha):
// colour = texture x vertex, alpha = the texture's
float4 psModTexAlpha(VSOut i) : COLOR { float4 t = tex2D(tex0, i.uv); return float4(t.rgb * i.col.rgb, t.a); }
