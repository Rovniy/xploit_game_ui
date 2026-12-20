// Draws a texture of the game the way a page needs it: the colour encoded as sRGB
// and multiplied by alpha, the bottom row first. HtmlView.SetTexture uses it. It
// lives in a Resources folder because nothing but Shader.Find refers to it, and a
// build drops such a shader.
Shader "Hidden/XploitGameUI/PageTexture"
{
    Properties
    {
        _MainTex ("Source", 2D) = "black" {}
        _Alpha ("0 straight, 1 premultiplied, 2 opaque", Float) = 0
    }

    SubShader
    {
        Cull Off
        Lighting Off
        ZWrite Off
        ZTest Always
        Blend One Zero

        Pass
        {
        CGPROGRAM
            #pragma vertex vert
            #pragma fragment frag
            #pragma target 3.0

            #include "UnityCG.cginc"

            struct appdata_t
            {
                float4 vertex   : POSITION; // 0 to 1 from the lower left corner
                float2 texcoord : TEXCOORD0;
            };

            struct v2f
            {
                float4 vertex   : SV_POSITION;
                float2 texcoord : TEXCOORD0;
            };

            sampler2D _MainTex;
            float _Alpha;

            v2f vert(appdata_t v)
            {
                v2f OUT;
                float2 position = v.vertex.xy * 2.0 - 1.0;
                #if UNITY_UV_STARTS_AT_TOP
                position.y = -position.y; // the first row in memory is the one at the top of clip space
                #endif
                OUT.vertex = float4(position, 0.5, 1.0);
                OUT.texcoord = v.texcoord;
                return OUT;
            }

            float4 frag(v2f IN) : SV_Target
            {
                // The target is as large as the source, so level 0 it is. The smaller
                // ones are made from the result.
                float4 color = tex2Dlod(_MainTex, float4(IN.texcoord, 0.0, 0.0));
                color.a = _Alpha > 1.5 ? 1.0 : saturate(color.a);
                if (_Alpha > 0.5 && _Alpha < 1.5)
                {
                    color.rgb /= max(color.a, 1.0 / 255.0);
                }
                color.rgb = saturate(color.rgb);
                #ifndef UNITY_COLORSPACE_GAMMA
                color.rgb = float3(LinearToGammaSpaceExact(color.r), LinearToGammaSpaceExact(color.g),
                                   LinearToGammaSpaceExact(color.b));
                #endif
                return float4(color.rgb * color.a, color.a);
            }
        ENDCG
        }
    }
}
