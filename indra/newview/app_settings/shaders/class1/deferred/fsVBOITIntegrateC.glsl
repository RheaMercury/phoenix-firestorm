/**
 * @file fsVBOITIntegrateC.glsl
 * @brief FSRenderAlphaVBOIT: sums the splatted extinction into the transmittance in front of every slice (fsvboit.cpp)
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * Phoenix Firestorm Viewer Source Code
 * Copyright (C) 2026, The Phoenix Firestorm Project, Inc.
 * Copyright (C) 2026, Trish
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation;
 * version 2.1 of the License only.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 *
 * The Phoenix Firestorm Project, Inc., 1831 Oakwood Drive, Fairmont, Minnesota 56031-3225 USA
 * http://www.firestormviewer.org
 * $/LicenseInfo$
 */

// The C++ side puts "#version 430 core" in front of this. One invocation per column of the low resolution grid
// (see fsVBOITF.glsl for the layout). Walks its slices front to back, writing the transmittance in front of
// each, and clears the extinction and the marks behind itself for the next splat, so no separate clear is needed
// (the first dispatch after an allocation is run for that alone).
//
// Most columns hold little or nothing, and each word read and each slice written costs the same, so the splat marks
// the parts of a column it added to (fs_vboit_touched, a bit for each 32nd of the words): only those are read. The
// parts in front of the first mark have a transmittance of 1. How many of them already hold it, from an earlier
// frame, is kept in fs_vboit_clear_parts, and those aren't written again: an empty column costs two reads.

layout(local_size_x = 8, local_size_y = 8) in;

layout(binding = 0, r32ui) uniform uimage3D fs_vboit_extinction;
layout(binding = 1, r32ui) uniform uimage2D fs_vboit_overflow;
layout(binding = 2, r16f) uniform writeonly image3D fs_vboit_transmittance;
layout(binding = 3, r32ui) uniform uimage2D fs_vboit_touched;
layout(binding = 4, r32ui) uniform uimage2D fs_vboit_clear_parts;

uniform ivec4 fs_vboit_size;    // grid width, height, physical slices to walk (even), all physical slices
uniform int fs_vboit_reset;     // 1: the images hold anything (just allocated): clear them

const float FS_VBOIT_PER_UNIT = 16.0 / 65535.0; // extinction per fixed point unit
const float FS_VBOIT_OPAQUE = 1.0e4;            // past an overflow

void main()
{
    ivec2 xy = ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(xy, fs_vboit_size.xy)))
    {
        return;
    }

    int all_words = fs_vboit_size.w / 2;
    if (fs_vboit_reset != 0)
    {
        for (int w = 0; w < all_words; ++w)
        {
            imageStore(fs_vboit_extinction, ivec3(xy, w), uvec4(0u));
            imageStore(fs_vboit_transmittance, ivec3(xy, w * 2), vec4(1.0));
            imageStore(fs_vboit_transmittance, ivec3(xy, w * 2 + 1), vec4(1.0));
        }
        imageStore(fs_vboit_overflow, xy, uvec4(0xFFFFFFFFu));
        imageStore(fs_vboit_touched, xy, uvec4(0u));
        imageStore(fs_vboit_clear_parts, xy, uvec4(32u));
        return;
    }

    int words_a_bit = (all_words + 31) / 32;                    // as fsVBOITTouch has it
    int parts = (fs_vboit_size.z / 2 + words_a_bit - 1) / words_a_bit;  // whole parts are walked
    int words = min(parts * words_a_bit, all_words);
    uint touched = imageLoad(fs_vboit_touched, xy).r;
    int first = touched != 0u ? findLSB(touched) : 32;          // the first part with something in it
    int kept = int(imageLoad(fs_vboit_clear_parts, xy).r);      // the parts that hold 1 already
    if (touched == 0u && kept >= parts)
    {
        return;                                                 // nothing there now, nor left there
    }
    int clear_parts = min(first, max(kept, parts));
    if (clear_parts != kept)
    {
        imageStore(fs_vboit_clear_parts, xy, uvec4(uint(clear_parts)));
    }

    uint overflow = 0xFFFFFFFFu;
    if (touched != 0u)
    {
        imageStore(fs_vboit_touched, xy, uvec4(0u));
        overflow = imageLoad(fs_vboit_overflow, xy).r;
        if (overflow != 0xFFFFFFFFu)
        {
            imageStore(fs_vboit_overflow, xy, uvec4(0xFFFFFFFFu));
        }
    }

    float optical = 0.0;    // in front of the slice
    // Eight words read before any is cleared or written: one at a time, each read waited for the store before it
    // (the same image), and the walk of a column ran at memory latency per word
    for (int w0 = min(first, kept) * words_a_bit; w0 < words; w0 += 8)
    {
        uint v[8];
        for (int j = 0; j < 8; ++j)
        {
            int w = w0 + j;
            bool there = w < words && (touched & (1u << uint(clamp(w / words_a_bit, 0, 31)))) != 0u; // amd-ok at most 31
            v[j] = there ? imageLoad(fs_vboit_extinction, ivec3(xy, w)).r : 0u;
        }
        for (int j = 0; j < 8 && w0 + j < words; ++j)
        {
            int w = w0 + j;
            if (v[j] != 0u)
            {
                imageStore(fs_vboit_extinction, ivec3(xy, w), uvec4(0u));
            }
            int k = w * 2;
            imageStore(fs_vboit_transmittance, ivec3(xy, k), vec4(exp(-optical)));
            optical = uint(k) >= overflow ? FS_VBOIT_OPAQUE : optical + float(v[j] & 0xFFFFu) * FS_VBOIT_PER_UNIT;
            imageStore(fs_vboit_transmittance, ivec3(xy, k + 1), vec4(exp(-optical)));
            optical = uint(k + 1) >= overflow ? FS_VBOIT_OPAQUE : optical + float(v[j] >> 16) * FS_VBOIT_PER_UNIT;
        }
    }
}
