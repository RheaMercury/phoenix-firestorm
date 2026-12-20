/**
 * @file class1/deferred/fsProbeVisibilityF.glsl
 *
 * FSRenderProbeVisibility (fsautoprobes.cpp): one face of an automatic reflection probe's visibility cube,
 * from the depth of the face just captured. Each output texel covers a block of the capture (1/16 of it on a
 * side) and holds the mean and the mean square of the distances from the probe to what it saw there, in units
 * of the probe's radius, capped at fs_vis_src.w (the sky). reflectionProbeF.glsl's fsAutoProbeWeight tests a
 * pixel against them (Chebyshev's inequality): a pixel farther from the probe than the probe could see in its
 * direction is behind something, a wall between them, and the probe gives it little light.
 *
 * 8 x 8 depth reads per output texel, at fixed points of its block: the capture is 4 times the probe's
 * resolution (512 for 128), so a block is 32 texels on a side and a read every 4 texels covers it evenly.
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * Phoenix Firestorm Viewer Source Code
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation;
 * version 2.1 of the License only.
 * $/LicenseInfo$
 */

/*[EXTRA_CODE_HERE]*/

out vec4 frag_color;

uniform sampler2D depthMap;
uniform vec2 fs_vis_clip;   // the face's near and far clip planes (m)
uniform vec4 fs_vis_src;    // the capture's width and height (texels), 1 / the probe's radius, the cap (radii)

// Distance along the face's axis of a depth buffer value, as deferredUtil.glsl's linearDepth
float fsVisLinearDepth(float d)
{
    float zn = fs_vis_clip.x;
    float zf = fs_vis_clip.y;
#ifdef REVERSE_Z
    return zn * zf / (zn + d * (zf - zn));
#else
    d = d * 2.0 - 1.0;
    return zn * 2.0 * zf / (zf + zn - d * (zf - zn));
#endif
}

void main()
{
    ivec2 cell = ivec2(gl_FragCoord.xy);
    vec2 size = fs_vis_src.xy;
    vec2 block = size / 16.0;
    ivec2 last = ivec2(size) - 1;
    float m1 = 0.0;
    float m2 = 0.0;
    for (int j = 0; j < 8; ++j)
    {
        for (int i = 0; i < 8; ++i)
        {
            vec2 p = (vec2(cell) + (vec2(i, j) + 0.5) / 8.0) * block;
            ivec2 ip = clamp(ivec2(p), ivec2(0), last);
            float d = texelFetch(depthMap, ip, 0).r;
#ifdef REVERSE_Z
            bool sky = d <= 0.0;
#else
            bool sky = d >= 1.0;
#endif
            float dist = fs_vis_src.w;
            if (!sky)
            {
                // along the ray through this texel, not the face's axis: a 90 degree face, so the ray is
                // (u, v, 1) for u and v of -1 to 1 across it
                vec2 uv = (vec2(ip) + 0.5) / size * 2.0 - 1.0;
                dist = min(fsVisLinearDepth(d) * sqrt(1.0 + dot(uv, uv)) * fs_vis_src.z, fs_vis_src.w);
            }
            m1 += dist;
            m2 += dist * dist;
        }
    }
    frag_color = vec4(m1 / 64.0, m2 / 64.0, 0.0, 1.0);
}
