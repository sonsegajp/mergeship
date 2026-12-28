@prism(type='hlsl', name='Fast3D HLSL Shader', version='1.0.0', description='Ported shader to prism', author='Emill & Prism Team')

@if(o_root_signature)
    @if(o_textures[0])
        #define RS "RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT | DENY_VERTEX_SHADER_ROOT_ACCESS), CBV(b0, visibility = SHADER_VISIBILITY_PIXEL), DescriptorTable(SRV(t0), visibility = SHADER_VISIBILITY_PIXEL), DescriptorTable(Sampler(s0), visibility = SHADER_VISIBILITY_PIXEL)"
    @end
    @if(o_textures[1])
        #define RS "RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT | DENY_VERTEX_SHADER_ROOT_ACCESS), CBV(b0, visibility = SHADER_VISIBILITY_PIXEL), DescriptorTable(SRV(t1), visibility = SHADER_VISIBILITY_PIXEL), DescriptorTable(Sampler(s1), visibility = SHADER_VISIBILITY_PIXEL)"
    @end
@end

struct PSInput {
    float4 position : SV_POSITION;
@if(o_relief)
    // MergeShip2: perspective interpolation recovers the surface's clip x, y and w at this pixel.
    float3 reliefClip : TEXCOORD2;
@end
@for(i in 0..2)
    @if(o_textures[i])
        float2 uv@{i} : TEXCOORD@{i};
        @{update_floats(2)}
        @for(j in 0..2)
            @if(o_clamp[i][j])
                @if(j == 0)
                    float texClampS@{i} : TEXCLAMPS@{i};
                @else
                    float texClampT@{i} : TEXCLAMPT@{i};
                @end
                @{update_floats(1)}
            @end
        @end
    @end
@end

@if(o_fog)
float4 fog : FOG;
@{update_floats(4)}
@end
@if(o_grayscale)
float4 grayscale : GRAYSCALE;
@{update_floats(4)}
@end

@for(i in 0..o_inputs)
    @if(o_alpha)
        float4 input@{i + 1} : INPUT@{i};
        @{update_floats(4)}
    @else
        float3 input@{i + 1} : INPUT@{i};
        @{update_floats(3)}
    @end
@end
};

@if(o_textures[0]) 
    Texture2D g_texture0 : register(t0);
    SamplerState g_sampler0 : register(s0);
@end
@if(o_textures[1]) 
    Texture2D g_texture1 : register(t1);
    SamplerState g_sampler1 : register(s1);
@end

@if(o_masks[0]) Texture2D g_textureMask0 : register(t2);
@if(o_masks[1]) Texture2D g_textureMask1 : register(t3);

@if(o_blend[0]) Texture2D g_textureBlend0 : register(t4);
@if(o_blend[1]) Texture2D g_textureBlend1 : register(t5);

cbuffer PerFrameCB : register(b0) {
    uint noise_frame;
    float noise_scale;
}

float random(in float3 value) {
    float random = dot(value, float3(12.9898, 78.233, 37.719));
    return frac(sin(random) * 143758.5453);
}

// 3 point texture filtering
// Original author: ArthurCarvalho
// Based on GLSL implementation by twinaphex, mupen64plus-libretro project.

@if(o_three_point_filtering && (o_textures[0] || o_textures[1]))
cbuffer PerDrawCB : register(b1) {
    struct {
        uint width;
        uint height;
        bool linear_filtering;
    } textures[2];
}
@end

@if(o_relief || (o_three_point_filtering && (o_textures[0] || o_textures[1])))
#define TEX_OFFSET(tex, tSampler, texCoord, off, texSize) tex.Sample(tSampler, texCoord - off / texSize)

float4 tex2D3PointFilter(in Texture2D tex, in SamplerState tSampler, in float2 texCoord, in float2 texSize) {
    float2 offset = frac(texCoord * texSize - float2(0.5, 0.5));
    offset -= step(1.0, offset.x + offset.y);
    float4 c0 = TEX_OFFSET(tex, tSampler, texCoord, offset, texSize);
    float4 c1 = TEX_OFFSET(tex, tSampler, texCoord, float2(offset.x - sign(offset.x), offset.y), texSize);
    float4 c2 = TEX_OFFSET(tex, tSampler, texCoord, float2(offset.x, offset.y - sign(offset.y)), texSize);
    return c0 + abs(offset.x)*(c1-c0) + abs(offset.y)*(c2-c0);
}
@end

@if(o_prim_depth)
cbuffer PerPrimDepthCB : register(b2) {
    float prim_depth;
    float3 _pad; // pad to 16-byte cbuffer alignment
}
@end

PSInput VSMain(
    float4 position : POSITION
@for(i in 0..2)
    @if(o_textures[i])
        , float2 uv@{i} : TEXCOORD@{i}
    @end
    @for(j in 0..2)
        @if(o_clamp[i][j])
            @if(j == 0)
                , float texClampS@{i} : TEXCLAMPS@{i}
            @else
                , float texClampT@{i} : TEXCLAMPT@{i}
            @end
        @end
    @end
@end
@if(o_fog)
    , float4 fog : FOG
@end
@if(o_grayscale)
    , float4 grayscale : GRAYSCALE
@end
@for(i in 0..o_inputs)
    @if(o_alpha)
        , float4 input@{i + 1} : INPUT@{i}
    @else
        , float3 input@{i + 1} : INPUT@{i}
    @end
@end
) {
    PSInput result;
    result.position = position;
    @if(o_relief)
        result.reliefClip = position.xyw;
    @end
    @for(i in 0..2)
        @if(o_textures[i])
            result.uv@{i} = uv@{i};
            @for(j in 0..2)
                @if(o_clamp[i][j])
                    @if(j == 0)
                        result.texClampS@{i} = texClampS@{i};
                    @else
                        result.texClampT@{i} = texClampT@{i};
                    @end
                @end
            @end
        @end
    @end

    @if(o_fog)
        result.fog = fog;
    @end

    @if(o_grayscale)
        result.grayscale = grayscale;
    @end

    @for(i in 0..o_inputs)
        @if(o_alpha)
            result.input@{i + 1} = input@{i + 1};
        @else
            result.input@{i + 1} = float4(input@{i + 1}, 1.0);
        @end
    @end

    return result;
}

@if(o_root_signature)
    [RootSignature(RS)]
@end

@if(srgb_mode)
    float4 fromLinear(float4 linearRGB){
        bool3 cutoff = linearRGB.rgb < float3(0.0031308, 0.0031308, 0.0031308);
        float3 higher = 1.055 * pow(linearRGB.rgb, float3(1.0 / 2.4, 1.0 / 2.4, 1.0 / 2.4)) - float3(0.055, 0.055, 0.055);
        float3 lower = linearRGB.rgb * float3(12.92, 12.92, 12.92);
        return float4(lerp(higher, lower, cutoff), linearRGB.a);
    }
@end

#define MOD(x, y) ((x) - (y) * floor((x)/(y)))
#define WRAP(x, low, high) MOD((x)-(low), (high)-(low)) + (low)

// MergeShip2 render styles (RenderStyle in interpreter.h)
@if(o_dither)
    // 4x4 ordered dither threshold in [0, 1)
    float msBayer2(float2 a) { a = floor(a); return frac(a.x / 2.0 + a.y * a.y * 0.75); }
    float msBayer4(float2 a) { return msBayer2(0.5 * a) * 0.25 + msBayer2(a); }
@end

struct PSOutput {
    float4 color : SV_TARGET;
    @if(o_prim_depth)
    float depth : SV_Depth;
    @end
};

@if(o_relief)
    // MergeShip2 surface relief. The camera and light come from this interpolated frame. The tile size is the
    // original UV period, even if the sampled texture came from a higher-resolution pack.
    @{r = o_relief_tile}
    cbuffer SurfaceReliefCB : register(b3) {
        float4 reliefLight;
        float4 reliefClipToEye;
        float4 reliefTile;
    }

    float4 msReliefSample(PSInput input, float2 uv) {
        uint2 size;
        g_texture@{r}.GetDimensions(size.x, size.y);
        @if(o_clamp[r][0])
            uv.x = clamp(uv.x, 0.5 / size.x, input.texClampS@{r});
        @end
        @if(o_clamp[r][1])
            uv.y = clamp(uv.y, 0.5 / size.y, input.texClampT@{r});
        @end
        // Keep the height continuous as the light turns, even when the colour sampler uses nearest texels.
        return tex2D3PointFilter(g_texture@{r}, g_sampler@{r}, uv, float2(size));
    }

    float msSurfaceRelief(PSInput input, float2 tc, float3 textureColor) {
        float3 eye = input.reliefClip * reliefClipToEye.xyz;
        float3 dx = ddx(eye), dy = ddy(eye);
        float3 normal = cross(dx, dy);
        normal *= rsqrt(max(dot(normal, normal), 1e-18));
        float2 tile = max(reliefTile.xy, 1.0);
        float2 du = ddx(tc) * tile, dv = ddy(tc) * tile;
        // Express the light along the two screen derivatives of the surface. Carry those distances into its UVs.
        // The common area factor cancels when taking a step of one texel. This works on mirrored and sloping faces.
        float2 along = du * dot(reliefLight.xyz, cross(dy, normal)) + dv * dot(reliefLight.xyz, cross(normal, dx));
        float2 stepUV = along * rsqrt(max(dot(along, along), 1e-18)) / tile;
        float4 toward = msReliefSample(input, tc + stepUV);
        float4 away = msReliefSample(input, tc - stepUV);
        const float3 luma = float3(0.299, 0.587, 0.114);
        float slope = dot(away.rgb - toward.rgb, luma);
        float fade = smoothstep(0.035, 0.22, dot(textureColor, luma));
        fade *= 1.0 - smoothstep(400.0, 1800.0, eye.z);
        fade *= 1.0 - smoothstep(0.65, 2.0, max(length(du), length(dv)));
        fade *= length(cross(normal, reliefLight.xyz));
        @if(o_texture_edge || o_alpha_threshold)
            fade *= min(toward.a, away.a);
        @end
        @if(o_masks[r])
            fade *= 1.0 - g_textureMask@{r}.Sample(g_sampler@{r}, tc).a;
        @end
        return clamp(slope * 0.65, -0.23, 0.23) * (reliefLight.w * fade);
    }
@end

PSOutput PSMain(PSInput input, float4 screenSpace : SV_Position) {
    @if(o_toon)
        // MergeShip2 toon style: the vertex shade in four flat bands (its hue kept)
        {
            float msLight = max(input.input@{o_shade_slot}.r, max(input.input@{o_shade_slot}.g, input.input@{o_shade_slot}.b));
            @if(o_style == 14)
                // (a surface whose light is painted into its vertex colours, the rooms: finer bands, soft edges)
                float msStep = msLight * 6.0;
                float msEdge = 0.2;
                float msBand = max((floor(msStep) + smoothstep(0.5 - msEdge, 0.5 + msEdge, frac(msStep))) / 6.0, 0.08);
            @else
                float msStep = msLight * 4.0;
                float msEdge = fwidth(msStep) * 0.75 + 0.0001;
                float msBand = max((floor(msStep) + smoothstep(0.5 - msEdge, 0.5 + msEdge, frac(msStep))) / 4.0, 0.125);
            @end
            input.input@{o_shade_slot}.rgb *= msBand / max(msLight, 0.0001);
        }
    @end
    @for(i in 0..2)
        @if(o_textures[i])
            float2 tc@{i} = input.uv@{i};
            @{s = o_clamp[i][0]}
            @{t = o_clamp[i][1]}
            @if(s || t)
                int2 texSize@{i};
                g_texture@{i}.GetDimensions(texSize@{i}.x, texSize@{i}.y);
                @if(s && t)
                    tc@{i} = clamp(tc@{i}, 0.5 / texSize@{i}, float2(input.texClampS@{i}, input.texClampT@{i}));
                @elseif(s)
                    tc@{i} = float2(clamp(tc@{i}.x, 0.5 / texSize@{i}.x, input.texClampS@{i}), tc@{i}.y);
                @else
                    tc@{i} = float2(tc@{i}.x, clamp(tc@{i}.y, 0.5 / texSize@{i}.y, input.texClampT@{i}));
                @end
            @end

            @if(o_three_point_filtering)
                float4 texVal@{i};
                if (textures[@{i}].linear_filtering) {
                    @if(o_masks[i])
                        texVal@{i} = tex2D3PointFilter(g_texture@{i}, g_sampler@{i}, tc@{i}, float2(textures[@{i}].width, textures[@{i}].height));
                        float2 maskSize@{i};
                        g_textureMask@{i}.GetDimensions(maskSize@{i}.x, maskSize@{i}.y);
                        float4 maskVal@{i} = tex2D3PointFilter(g_textureMask@{i}, g_sampler@{i}, tc@{i}, maskSize@{i});
                        @if(o_blend[i])
                            float4 blendVal@{i} = tex2D3PointFilter(g_textureBlend@{i}, g_sampler@{i}, tc@{i}, float2(textures[@{i}].width, textures[@{i}].height));
                        @else
                            float4 blendVal@{i} = float4(0, 0, 0, 0);
                        @end

                        texVal@{i} = lerp(texVal@{i}, blendVal@{i}, maskVal@{i}.a);
                    @else
                        texVal@{i} = tex2D3PointFilter(g_texture@{i}, g_sampler@{i}, tc@{i}, float2(textures[@{i}].width, textures[@{i}].height));
                    @end
                } else {
                    texVal@{i} = g_texture@{i}.Sample(g_sampler@{i}, tc@{i});
                    @if(o_masks[i])
                        @if(o_blend[i])
                            float4 blendVal@{i} = g_textureBlend@{i}.Sample(g_sampler@{i}, tc@{i});
                        @else
                            float4 blendVal@{i} = float4(0, 0, 0, 0);
                        @end
                        texVal@{i} = lerp(texVal@{i}, blendVal@{i}, g_textureMask@{i}.Sample(g_sampler@{i}, tc@{i}).a);
                    @end
                }
            @else
                float4 texVal@{i} = g_texture@{i}.Sample(g_sampler@{i}, tc@{i});
                @if(o_masks[i])
                    @if(o_blend[i])
                        float4 blendVal@{i} = g_textureBlend@{i}.Sample(g_sampler@{i}, tc@{i});
                    @else
                        float4 blendVal@{i} = float4(0, 0, 0, 0);
                    @end
                    texVal@{i} = lerp(texVal@{i}, blendVal@{i}, g_textureMask@{i}.Sample(g_sampler@{i}, tc@{i}).a);
                @end
            @end
        @end
    @end

    @if(o_alpha) 
        float4 texel;
    @else
        float3 texel;
    @end

    @if(o_2cyc)
        @{f_range = 2}
    @else
        @{f_range = 1}
    @end

    @for(c in 0..f_range)
        @if(c == 1)
            @if(o_alpha)
                @if(o_c[c][1][2] == SHADER_COMBINED)
                    texel.a = WRAP(texel.a, -1.01, 1.01);
                @else
                    texel.a = WRAP(texel.a, -0.51, 1.51);
                @end
            @end

            @if(o_c[c][0][2] == SHADER_COMBINED)
                texel.rgb = WRAP(texel.rgb, -1.01, 1.01);
            @else
                texel.rgb = WRAP(texel.rgb, -0.51, 1.51);
            @end
        @end

        @if(!o_color_alpha_same[c] && o_alpha)
            texel = float4(@{
            append_formula(o_c[c], o_do_single[c][0],
                           o_do_multiply[c][0], o_do_mix[c][0], false, false, true, c == 0)
            }, @{append_formula(o_c[c], o_do_single[c][1],
                           o_do_multiply[c][1], o_do_mix[c][1], true, true, true, c == 0)
            });
        @else
            texel = @{append_formula(o_c[c], o_do_single[c][0],
                           o_do_multiply[c][0], o_do_mix[c][0], o_alpha, false,
                           o_alpha, c == 0)};
        @end
    @end

    @if(o_relief)
        // Take derivatives before cutout pixels are discarded.
        float relief = msSurfaceRelief(input, tc@{o_relief_tile}, texVal@{o_relief_tile}.rgb);
    @end
    @if(o_texture_edge && o_alpha)
        if (texel.a > 0.19) texel.a = 1.0; else discard;
    @end

    texel = WRAP(texel, -0.51, 1.51);
    texel = clamp(texel, 0.0, 1.0);
    @if(o_relief)
        texel.rgb = saturate(texel.rgb * (1.0 + relief));
    @end
    // TODO discard if alpha is 0?
    @if(o_fog)
        @if(o_alpha)
            texel = float4(lerp(texel.rgb, input.fog.rgb, input.fog.a), texel.a);
        @else
            texel = lerp(texel, input.fog.rgb, input.fog.a);
        @end
    @end

    @if(o_grayscale)
        float intensity = (texel.r + texel.g + texel.b) / 3.0;
        float3 new_texel = input.grayscale.rgb * intensity;
        texel.rgb = lerp(texel.rgb, new_texel, input.grayscale.a);
    @end

    // MergeShip2 render styles: the colour filters, on the finished colour
    @if(o_style == 5)
        texel.rgb = floor(texel.rgb * 31.0 + msBayer4(screenSpace.xy)) / 31.0;
    @end
    @if(o_style == 6)
        {
            // an 8-bit console's palette: twelve hues, grey or coloured, in six steps of brightness
            float msV = max(texel.r, max(texel.g, texel.b));
            float msD = msV - min(texel.r, min(texel.g, texel.b));
            float msS = msD / max(msV, 0.25);
            float msH = 0.0;
            if (msD > 0.0001) {
                if (msV == texel.r) {
                    msH = (texel.g - texel.b) / msD;
                } else if (msV == texel.g) {
                    msH = 2.0 + (texel.b - texel.r) / msD;
                } else {
                    msH = 4.0 + (texel.r - texel.g) / msD;
                }
                msH = frac(msH / 6.0);
            }
            msH = floor(msH * 12.0 + 0.5) / 12.0;
            msS = msS < 0.2 ? 0.0 : (msS < 0.55 ? 0.5 : 0.9);
            msV = min(floor(sqrt(msV) * 5.0 + 0.35 + 0.3 * msBayer4(screenSpace.xy)) / 5.0, 1.0);
            msV = msV * msV;
            float3 msK = saturate(abs(frac(float3(msH, msH, msH) + float3(1.0, 2.0 / 3.0, 1.0 / 3.0)) * 6.0 - 3.0) - 1.0);
            texel.rgb = msV * lerp(float3(1.0, 1.0, 1.0), msK, msS);
        }
    @end
    @if(o_style == 8)
        texel.rgb = dot(texel.rgb, float3(0.299, 0.587, 0.114)).xxx;
    @end
    @if(o_style == 9)
        texel.rgb = min(float3(dot(texel.rgb, float3(0.393, 0.769, 0.189)), dot(texel.rgb, float3(0.349, 0.686, 0.168)),
                               dot(texel.rgb, float3(0.272, 0.534, 0.131))), float3(1.0, 1.0, 1.0));
    @end
    @if(o_style == 10)
        texel.rgb = float3(1.0, 1.0, 1.0) - texel.rgb;
    @end
    @if(o_style == 11)
        {
            float msL = dot(texel.rgb, float3(0.299, 0.587, 0.114));
            texel.rgb = float3(0.10, 1.0, 0.20) * min(msL * 1.5 + 0.04, 1.0) *
                        (0.82 + 0.18 * step(1.0, MOD(screenSpace.y, 2.0)));
        }
    @end
    @if(o_style == 12)
        {
            float msT = dot(texel.rgb, float3(0.299, 0.587, 0.114)) * 4.0;
            float3 msC = lerp(float3(0.0, 0.0, 0.2), float3(0.25, 0.0, 0.8), saturate(msT));
            msC = lerp(msC, float3(0.9, 0.1, 0.25), saturate(msT - 1.0));
            msC = lerp(msC, float3(1.0, 0.8, 0.0), saturate(msT - 2.0));
            texel.rgb = lerp(msC, float3(1.0, 1.0, 1.0), saturate(msT - 3.0));
        }
    @end
    @if(o_style == 13)
        {
            float msQ = floor(dot(texel.rgb, float3(0.299, 0.587, 0.114)) * 3.0 + msBayer4(screenSpace.xy));
            float3 msC = lerp(float3(0.06, 0.22, 0.06), float3(0.19, 0.38, 0.19), saturate(msQ));
            msC = lerp(msC, float3(0.55, 0.67, 0.06), saturate(msQ - 1.0));
            texel.rgb = lerp(msC, float3(0.61, 0.74, 0.06), saturate(msQ - 2.0));
        }
    @end

    @if(o_alpha && o_noise)
        float2 coords = screenSpace.xy * noise_scale;
        texel.a *= round(saturate(random(float3(floor(coords), noise_frame)) + texel.a - 0.5));
    @end

    @if(o_alpha)
        @if(o_alpha_threshold)
            if (texel.a < 8.0 / 256.0) discard;
        @end
        @if(o_invisible)
            texel.a = 0.0;
        @end
    @end

    PSOutput output;
    @if(o_alpha)
        @if(srgb_mode)
            output.color = fromLinear(texel);
        @else
            output.color = texel;
        @end
    @else
        @if(srgb_mode)
            output.color = fromLinear(float4(texel, 1.0));
        @else
            output.color = float4(texel, 1.0);
        @end
    @end
    @if(o_prim_depth)
        output.depth = prim_depth;
    @end
    return output;
}
