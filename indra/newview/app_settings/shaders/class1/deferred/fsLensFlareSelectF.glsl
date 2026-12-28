// SPDX-License-Identifier: LGPL-2.1-only
// Copyright (C) 2026, Trish
//
// High quality lens flare (FSRenderLensFlareHQ): keep the strongest of the lights the pick pass
// found, one per column of an 8 x 2 target (the same layout as the pick target). A light that only
// just makes the cut fades by how far it is ahead of the first one left out, so two lights of
// about the same strength trading places do not pop their flares on and off.

/*[EXTRA_CODE_HERE]*/

out vec4 frag_color;

uniform sampler2D diffuseRect;  // the pick target, 32 x 2

const int PICKS = 32;
const int KEEP = 8;

void main()
{
    int k = int(gl_FragCoord.x);
    int row = int(gl_FragCoord.y);
    // Down from the strongest, one rank at a time (ties go to the lower index), to the one ranked k, and for the last
    // kept one further, to the first left out. Ranking every pick against every other took twice the time.
    vec2 taken[KEEP + 1];
    int chosen = -1;
    vec4 light = vec4(0.0);
    float first_out = 0.0;
    float last_e = 1e30;
    int last_i = -1;
    int ranks = (row == 0 && k == KEEP - 1) ? KEEP + 1 : k + 1;
    for (int r = 0; r < ranks; ++r)
    {
        int best = -1;
        vec4 best_pick = vec4(0.0);
        for (int i = 0; i < PICKS; ++i)
        {
            vec4 p = texelFetch(diffuseRect, ivec2(i, 0), 0);
            if (p.z > best_pick.z && (p.z < last_e || (p.z == last_e && i > last_i)))
            {
                // One light once: a lamp on a tile corner was every touching tile's peak, and the refinement (which may
                // cross into the next tile) placed them all on the same texel, so it took up to four of the eight slots
                // and its flare was drawn four times over. The strongest keeps it.
                bool seen = false;
                for (int j = 0; j < r; ++j)
                {
                    seen = seen || all(lessThan(abs(taken[j] - p.xy), vec2(1e-4))); // amd-ok only the r already taken
                }
                if (!seen)
                {
                    best = i;
                    best_pick = p;
                }
            }
        }
        if (best < 0)
        {
            break;
        }
        taken[r] = best_pick.xy;
        last_e = best_pick.z;
        last_i = best;
        if (r == k)
        {
            chosen = best;
            light = best_pick;
        }
        if (r == KEEP)
        {
            first_out = best_pick.z;
        }
    }
    if (chosen < 0)
    {
        frag_color = vec4(0.0);
        return;
    }
    if (row != 0)
    {
        frag_color = texelFetch(diffuseRect, ivec2(chosen, row), 0);
        return;
    }
    // Eased only at the cutoff: the last kept fades as the first left out closes on it, so they trade places
    // without a pop. Each rank above it is a full step clear: with nine equal lights every kept one's lead
    // was 0 and all eight vanished.
    float lead = (light.z - first_out) / max(0.5 * light.z, 1e-6) + float(KEEP - 1 - k);
    light.z *= clamp(lead, 0.0, 1.0);
    frag_color = light;
}
