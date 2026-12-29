/**
 * @file fsshadermgr.cpp
 * @brief Firestorm additions to LLShaderMgr, see fsshadermgr.h.
 *
 * $LicenseInfo:firstyear=2026&license=fsviewerlgpl$
 * Phoenix Firestorm Viewer Source Code
 * Copyright (C) 2010, Linden Research, Inc.
 * Copyright (C) 2026, The Phoenix Firestorm Project, Inc.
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

#include "linden_common.h"

#include "fsshadermgr.h"
#include "fsstatslog.h"

#include "llshadermgr.h"
#include "llrender.h"
#include "llgl.h"
#include "llfile.h"
#include "fsdiskthread.h"
#include "hbxxh.h"
#include "lldir.h"
#include "lltimer.h"
#include "llstring.h"
#include "llsdserialize.h"

#include <algorithm>
#include <cstring>
#include <functional>
#include <iterator>
#include <memory>
#include <set>
#include <sstream>

// Parallel shader compile: every object compiled while a batch runs. A failed batch must delete
// them, not detach them like the shared objects of earlier phases, although they are in the object maps too.
std::vector<GLuint> sFSBatchObjects;

// A global define read here, in fsAddFeatureShaderCode, fsAddDiffuseLookupLod or the fsAttach*Fails functions
// reaches every program: list it in FS_REUSE_ALWAYS too (shader reload reuse, below)
void fsAddGlobalShaderDefines(GLchar** extra_code_text, GLuint& extra_code_count, std::map<std::string, std::string>* defines)
{
    // Shader binary cache hardening and rigged mesh defines (ad57913d7d1)
    if (LLRender::sGBufferNormHDR)
    {
        extra_code_text[extra_code_count++] = strdup("#define GBUFFER_NORM_HDR 1\n");
    }

    // Keep the PBR punctual-light scale and safety ceiling consistent across
    // separately compiled shader objects.
    extra_code_text[extra_code_count++] = strdup("#define PUNCTUAL_LIGHT_SCALE      3.0\n");
    extra_code_text[extra_code_count++] = strdup("#define MAX_PUNCTUAL_RADIANCE     65504.0\n");

    // Skinning helpers and their consumers are compiled as separate shader
    // objects. Supply the test defines to both without changing the scope of
    // the other global defines used to load basic shader dependencies.
    // FSRenderReverseZ: the depth convention reaches every object too (fsreversez.h)
    // Weather: FS_WEATHER too, so a program's own files (the soften, light, sky, cloud and alpha programs) see it; it is
    // a global define only, which the program files would not get otherwise
    for (const char* name : { "RIGGED_PRECISE_MATH", "SKIN_PRECISE", "REVERSE_Z", "FS_WEATHER" })
    {
        // FS_NO_WEATHER: a copy built without the weather's code, for while there is none to show (fstiledsoften.cpp)
        if (defines && strcmp(name, "FS_WEATHER") == 0 && defines->count("FS_NO_WEATHER"))
        {
            continue;
        }
        auto global = LLGLSLShader::sGlobalDefines.find(name);
        if (global != LLGLSLShader::sGlobalDefines.end() && (!defines || defines->count(name) == 0))
        {
            std::string define = "#define " + global->first + " " + global->second + "\n";
            extra_code_text[extra_code_count++] = (GLchar*)strdup(define.c_str());
        }
    }
}

void fsAddFeatureShaderCode(GLchar** extra_code_text, GLuint& extra_code_count, GLenum type, std::map<std::string, std::string>* defines, const std::string& filename)
{
    // Skin SSS (FSRenderSkinSSS): avatar g-buffer writers, the rigged variants
    // (HAS_SKIN) and the system avatar (AVATAR_CLOTH is only defined for it), bias their flag by
    // 0.05 so fsSkinSSSF.glsl can find avatar pixels. GET_GBUFFER_FLAG's 0.1 tolerance still
    // matches, so every other reader is unaffected.
    // Rigged batches that are no avatar skin (an animesh's ears, tails, wings, and with FSRenderSkinBakesOnly
    // everything but Bakes on Mesh faces) take the bias back off with FS_SKIN_EXCLUDE_VALUE at 1: the
    // fs_skin_exclude uniform, set per batch (LLRenderPass::fsApplySkinExclude), or in the GPU-driven
    // programs (FS_GDD, FS_GDD_MATERIAL, FS_GDD_LEGACY) the draw record's bit their vertex shader passes on.
    if (type == GL_FRAGMENT_SHADER && LLGLSLShader::sGlobalDefines.count("FS_SKIN_SSS"))
    {
        extra_code_text[extra_code_count++] = strdup("#if defined(HAS_SKIN)\n"
                                                     "#if defined(FS_GDD) || defined(FS_GDD_MATERIAL) || defined(FS_GDD_LEGACY)\n"
                                                     "flat in float fs_gdd_skin_exclude;\n"
                                                     "#define FS_SKIN_EXCLUDE_VALUE fs_gdd_skin_exclude\n"
                                                     "#else\n"
                                                     "uniform float fs_skin_exclude;\n"
                                                     "#define FS_SKIN_EXCLUDE_VALUE fs_skin_exclude\n"
                                                     "#endif\n"
                                                     "#undef GBUFFER_FLAG_HAS_ATMOS\n#define GBUFFER_FLAG_HAS_ATMOS (0.39 - 0.05 * FS_SKIN_EXCLUDE_VALUE)\n"
                                                     "#undef GBUFFER_FLAG_HAS_PBR\n#define GBUFFER_FLAG_HAS_PBR (0.72 - 0.05 * FS_SKIN_EXCLUDE_VALUE)\n"
                                                     "#elif defined(AVATAR_CLOTH)\n"
                                                     "#undef GBUFFER_FLAG_HAS_ATMOS\n#define GBUFFER_FLAG_HAS_ATMOS 0.39\n"
                                                     "#undef GBUFFER_FLAG_HAS_PBR\n#define GBUFFER_FLAG_HAS_PBR 0.72\n"
                                                     "#endif\n");
    }
    // Backlit foliage (FSRenderFoliage): alpha masked g-buffer writers (leaves, grass) bias their
    // flag by -0.05 through FS_MASK_FLAG so softenLightF.glsl can find them. Avatars keep the
    // skin marking above. Still within GET_GBUFFER_FLAG's 0.1 tolerance for every other reader.
    // Weather: also while the weather is loaded (FS_WEATHER): the lying snow finds foliage by it too
    // An alpha mask does not make a leaf: a rock or a wall whose texture also holds a few tree cards is masked as a
    // whole. Marked, such rock took snow as leaves do, up to vertical and level on each texel of the roof map: rows of
    // white squares. So a pixel stays unmarked where its texture is whole (FS_MASK_WHOLE): mostly opaque (mean alpha
    // from 0.7, as the shelter map's passes tell a roof from leaves) and opaque around the pixel (the mip with 64
    // texels a side), which leaves the tree cards of the same texture marked.
    if (type == GL_FRAGMENT_SHADER)
    {
        if (LLGLSLShader::sGlobalDefines.count("FS_FOLIAGE") || LLGLSLShader::sGlobalDefines.count("FS_WEATHER"))
        {
            extra_code_text[extra_code_count++] = strdup("#if defined(HAS_SKIN) || defined(AVATAR_CLOTH)\n"
                                                         "#define FS_MASK_FLAG(f, masked, whole) (f)\n"
                                                         "#else\n"
                                                         "#define FS_MASK_FLAG(f, masked, whole) (((masked) && !(whole)) ? (f) - 0.05 : (f))\n"
                                                         "#endif\n"
                                                         "#define FS_MASK_LOCAL_LOD(tex) max(log2(float(max(textureSize(tex, 0).x, textureSize(tex, 0).y))) - 6.0, 0.0)\n"
                                                         "#define FS_MASK_WHOLE(tex, uv) (textureLod(tex, uv, 20.0).a >= 0.7 && "
                                                         "textureLod(tex, uv, FS_MASK_LOCAL_LOD(tex)).a > 0.95)\n");
        }
        else
        {
            extra_code_text[extra_code_count++] = strdup("#define FS_MASK_FLAG(f, masked, whole) (f)\n");
        }
        // Weather: the legacy terrain marks its flag 0.33 (FS_TERRAIN_FLAG, terrainF.glsl), so the lying snow and the
        // rain take its G-buffer normal, the smooth vertex normal with no normal map in it, for their slope decisions
        // (fsSnowPassF.glsl fs_weather_lie_n). Within 0.02 of 0.34 (the tightest test for a plain legacy surface:
        // sunLightSSAOF.glsl, fsDeepSnowF.glsl) and clear of the foliage (0.29) and skin (0.39) marks. Only in the HDR
        // G-buffer, whose normal alpha has 16 bits (in the 2 bits of RGB10_A2 0.33 and 0.34 read the same). Without the
        // weather or without it the terrain writes 0.34 as before.
        if (LLGLSLShader::sGlobalDefines.count("FS_WEATHER") && LLRender::sGBufferNormHDR)
        {
            extra_code_text[extra_code_count++] = strdup("#define FS_TERRAIN_FLAG 0.33\n");
        }
        else
        {
            extra_code_text[extra_code_count++] = strdup("#define FS_TERRAIN_FLAG GBUFFER_FLAG_HAS_ATMOS\n");
        }
    }
    // Alpha test that holds up at a distance (FSRenderAlphaCoverage): mip filtering averages a
    // leaf's alpha down below the cutoff, so trees, grass and fences thin out with distance. The
    // alpha masked G-buffer and shadow shaders multiply the alpha they compare with the cutoff by
    // FS_ALPHA_SCALE(FS_ALPHA_LOD(texture, uv)), 1 + fs_alpha_coverage per mip level below the
    // top one (Golus 2017, after Castano 2010), so the full size mip tests as before. GLSL 4 asks
    // the hardware which mip it samples; GLSL 1.50/3.30 estimates it from the derivatives,
    // allowing for 16x anisotropic filtering. Macros and one uniform only: a function defined in
    // two shader objects of one program would not link.
    if (type == GL_FRAGMENT_SHADER && LLGLSLShader::sGlobalDefines.count("FS_ALPHA_COVERAGE"))
    {
        if (!defines || defines->count("FS_ALPHA_COVERAGE") == 0)
        {
            extra_code_text[extra_code_count++] = strdup("#define FS_ALPHA_COVERAGE 1\n");
        }
        extra_code_text[extra_code_count++] = strdup("uniform float fs_alpha_coverage;\n");
        extra_code_text[extra_code_count++] = strdup("#if __VERSION__ >= 400\n"
                                                     "#define FS_ALPHA_LOD(tex, uv) textureQueryLod(tex, uv).x\n"
                                                     "#else\n"
                                                     "#define FS_ALPHA_LOD_TEXELS(t) (0.5 * log2(max(max(min(dot(dFdx(t), dFdx(t)), dot(dFdy(t), dFdy(t))), "
                                                     "max(dot(dFdx(t), dFdx(t)), dot(dFdy(t), dFdy(t))) * (1.0 / 256.0)), 1e-8)))\n"
                                                     "#define FS_ALPHA_LOD(tex, uv) FS_ALPHA_LOD_TEXELS((uv) * vec2(textureSize(tex, 0)))\n"
                                                     "#endif\n"
                                                     "#define FS_ALPHA_SCALE(lod) (1.0 + fs_alpha_coverage * max((lod), 0.0))\n");
    }

    // Weather: the shelter map's alpha tests sample the texture this many levels finer
    // than the map's texel asks for (fs_shelter_lod_bias, set by FSShelterMap for its pass, 0 for
    // every other one): the hardware's mip filtering averages a canopy's leaf alpha below the cutoff
    // over a 15.6 cm texel, a point sample keeps the leaves' true coverage. Before the indexed
    // diffuseLookup below, which takes it too. Only while the weather is loaded (FS_WEATHER); otherwise
    // the names are constants the compiler folds away, and the shadow programs are as before.
    if (type == GL_FRAGMENT_SHADER)
    {
        const bool weather = LLGLSLShader::sGlobalDefines.count("FS_WEATHER") > 0;
        static const char* const shelter[] = { "deferred/shadowAlphaMaskF.glsl", "deferred/treeShadowF.glsl",
                                               "deferred/pbrShadowAlphaMaskF.glsl" };
        for (const char* name : shelter)
        {
            const size_t len = strlen(name);
            if (filename.size() >= len && filename.compare(filename.size() - len, len, name) == 0 &&
                (filename.size() == len || filename[filename.size() - len - 1] == '/'))
            {
                // fs_shelter_bias_add: raised by the shader to read a texture's mean alpha (its last mip) in the pass
                extra_code_text[extra_code_count++] = weather ?
                    strdup("uniform float fs_shelter_lod_bias;\n"
                           "float fs_shelter_bias_add = 0.0;\n"
                           "#define texture(s, c) texture((s), (c), fs_shelter_lod_bias + fs_shelter_bias_add)\n") :
                    strdup("#define fs_shelter_lod_bias 0.0\n"
                           "float fs_shelter_bias_add = 0.0;\n");
                break;
            }
        }
    }

    // FSRenderFSR: the material shaders sample their textures with the jitter's texture LOD
    // bias (fs_jitter_lod_bias, which LLRender::syncMatrices sets: FSFSR::lodBias while FSR's
    // jitter is on, 0 for every other pass, see fstaajitter.h). Only these files: each samples only
    // 2D textures and cube maps with texture(sampler, coord), which takes a bias in a fragment shader,
    // so every call there can take it. Before the indexed diffuseLookup below, which takes it too.
    if (type == GL_FRAGMENT_SHADER && LLGLSLShader::sGlobalDefines.count("FS_JITTER_LOD_BIAS"))
    {
        static const char* const biased[] = {
            "deferred/avatarF.glsl", "deferred/bumpF.glsl", "deferred/diffuseAlphaMaskF.glsl",
            "deferred/diffuseAlphaMaskIndexedF.glsl", "deferred/diffuseAlphaMaskNoColorF.glsl", "deferred/diffuseF.glsl",
            "deferred/diffuseIndexedF.glsl", "deferred/fullbrightF.glsl", "deferred/materialF.glsl", "deferred/pbropaqueF.glsl",
            "deferred/pbralphaF.glsl", "deferred/terrainF.glsl", "deferred/treeF.glsl", "deferred/alphaF.glsl",
            "gltf/pbrmetallicroughnessF.glsl" };
        bool bias = false;
        for (const char* name : biased)
        {
            const size_t len = strlen(name);
            if (filename.size() >= len && filename.compare(filename.size() - len, len, name) == 0 &&
                (filename.size() == len || filename[filename.size() - len - 1] == '/'))
            {
                bias = true;
                break;
            }
        }
        if (bias)
        {
            extra_code_text[extra_code_count++] = strdup("uniform float fs_jitter_lod_bias;\n"
                                                         "#define texture(s, c) texture((s), (c), fs_jitter_lod_bias)\n");
        }
    }
}

void fsAddDiffuseLookupLod(GLchar** extra_code_text, GLuint& extra_code_count, GLenum type, S32 texture_index_channels)
{
    // FSRenderAlphaCoverage: the mip level diffuseLookup samples, for FS_ALPHA_SCALE
    if (texture_index_channels > 0 && type == GL_FRAGMENT_SHADER && LLGLSLShader::sGlobalDefines.count("FS_ALPHA_COVERAGE"))
    {
        extra_code_text[extra_code_count++] = strdup("float fsDiffuseLookupLod(vec2 texcoord)\n{\n");
        if (texture_index_channels == 1)
        {
            extra_code_text[extra_code_count++] = strdup("\treturn FS_ALPHA_LOD(tex0, texcoord);\n");
        }
        else
        {
            for (S32 i = 0; i < texture_index_channels; ++i)
            {
                std::string if_string = llformat("\t%sif (vary_texture_index == %d) { return FS_ALPHA_LOD(tex%d, texcoord); }\n", i > 0 ? "else " : "", i, i);
                extra_code_text[extra_code_count++] = strdup(if_string.c_str());
            }
            extra_code_text[extra_code_count++] = strdup("\treturn 0.0;\n");
        }
        extra_code_text[extra_code_count++] = strdup("}\n");
    }
    // Whether the texture diffuseLookup samples is whole around a pixel, for FS_MASK_FLAG (fsAddFeatureShaderCode)
    if (texture_index_channels > 0 && type == GL_FRAGMENT_SHADER &&
        (LLGLSLShader::sGlobalDefines.count("FS_FOLIAGE") || LLGLSLShader::sGlobalDefines.count("FS_WEATHER")))
    {
        std::string code = "bool fsDiffuseLookupWhole(vec2 texcoord)\n{\n";
        for (S32 i = 0; i < texture_index_channels; ++i)
        {
            if (texture_index_channels > 1)
            {
                code += llformat("\tif (vary_texture_index == %d)\n", i);
            }
            code += llformat("\t{ return FS_MASK_WHOLE(tex%d, texcoord); }\n", i);
        }
        if (texture_index_channels > 1)
        {
            code += "\treturn false;\n";
        }
        code += "}\n";
        extra_code_text[extra_code_count++] = strdup(code.c_str());
    }
}

void fsCheckShaderCacheSupport(bool& mShaderCacheEnabled)
{
    // Shader binary cache hardening (ad57913d7d1)
    if (mShaderCacheEnabled)
    {
        GLint num_binary_formats = 0;
        glGetIntegerv(GL_NUM_PROGRAM_BINARY_FORMATS, &num_binary_formats);
        const bool have_entry_points = glProgramParameteri && glGetProgramBinary && glProgramBinary;
        if (!have_entry_points || num_binary_formats <= 0)
        {
            LL_WARNS("ShaderMgr") << "Disabling shader binary cache: "
                                   << (have_entry_points ? "driver reports " : "required entry point missing; driver reports ")
                                   << num_binary_formats << " program binary format(s)" << LL_ENDL;
            mShaderCacheEnabled = false;
        }
    }
}

bool fsWriteProgramBinaryAsync(const std::string& path, const std::vector<U8>& data)
{
    auto bytes = std::make_shared<std::vector<U8>>(data); // a copy: tens of KB, freed on the disk thread
    return FSDiskThread::post([path, bytes]()
    {
        std::error_code ec;
        LLFile filep = LLFile(path, LLFile::out | LLFile::binary, ec);
        if (filep)
        {
            filep.write(bytes->data(), bytes->size(), ec);
            filep.close();
        }
    });
}

// The binary cache's index, as persistShaderCacheMetadata writes it (without its pruning of old entries, which the
// next load does), for programs built after a load. Built here, written on the disk thread through a temporary file
// so a reader never sees half of it; written in place when the disk thread is off.
void LLShaderMgr::fsPersistCacheIndexIfDirty()
{
    constexpr F64 QUIET_SECONDS = 5.0; // a batch of programs built together is written once
    if (mFSCacheIndexDirtySince == 0.0 || LLTimer::getTotalSeconds() - mFSCacheIndexDirtySince < QUIET_SECONDS)
    {
        return;
    }
    mFSCacheIndexDirtySince = 0.0;
    if (!mShaderCacheEnabled || mShaderCacheVersion.isNull() || mShaderCacheDir.empty() || mShaderBinaryCache.empty())
    {
        return;
    }

    LLSD out;
    out["version"] = mShaderCacheVersion;
    out["shaders"] = LLSD::emptyMap();
    LLSD& shaders = out["shaders"];
    for (const auto& entry : mShaderBinaryCache)
    {
        LLSD data = LLSD::emptyMap();
        data["binary_format"] = LLSD::Integer(entry.second.mBinaryFormat);
        data["binary_size"] = LLSD::Integer(entry.second.mBinaryLength);
        data["last_used"] = LLSD::Real(entry.second.mLastUsedTime);
        shaders[entry.first.asString()] = data;
    }
    auto bytes = std::make_shared<std::string>();
    {
        std::ostringstream stream;
        LLSDSerialize::toBinary(out, stream);
        *bytes = stream.str();
    }
    const std::string path = gDirUtilp->add(mShaderCacheDir, "shaderdata.llsd");
    auto write = [path, bytes]()
    {
        const std::string temp = path + ".tmp";
        std::error_code ec;
        {
            LLFile filep = LLFile(temp, LLFile::out | LLFile::binary, ec);
            if (!filep)
            {
                return;
            }
            filep.write(bytes->data(), bytes->size(), ec);
            filep.close();
        }
        if (!ec)
        {
            LLFile::rename(temp, path);
        }
        else
        {
            LLFile::remove(temp, ENOENT);
        }
    };
    if (!FSDiskThread::post(write))
    {
        write();
    }
    FS_STATS("FSShaderLoad") << "Shader binary cache index written again for programs built after the load ("
                             << shaders.size() << " entries)" << LL_ENDL;
}

void fsAddReservedUniforms(std::vector<std::string>& mReservedUniforms)
{
    // Coloured shadows
    mReservedUniforms.push_back("coloredShadowMap0");
    mReservedUniforms.push_back("coloredShadowMap1");
    // Water fog variation
    mReservedUniforms.push_back("fs_water_fog_noise");
    mReservedUniforms.push_back("fs_water_fog_vtw0");
    mReservedUniforms.push_back("fs_water_fog_vtw1");
    mReservedUniforms.push_back("fs_water_fog_vtw2");
    // Bent normals and screen-space indirect light
    mReservedUniforms.push_back("fs_indirect_gi");
    mReservedUniforms.push_back("fs_indirect_bent");
    mReservedUniforms.push_back("fs_indirect_gi_history");
    mReservedUniforms.push_back("fs_indirect_bent_history");
    mReservedUniforms.push_back("fs_hero_planar"); // planar mirror view
}

// Parallel shader compile (FSPerfParallelShaderCompile)
#ifndef GL_COMPLETION_STATUS_KHR
#define GL_COMPLETION_STATUS_KHR 0x91B1
#endif

bool LLShaderMgr::fsRunBatched(const std::function<bool()>& load_phase)
{
    if (!mFSParallelRequested || !gGLManager.mHasParallelShaderCompile || mFSBatching)
    {
        return load_phase();
    }

    LL_PROFILE_ZONE_SCOPED_CATEGORY_SHADER;

    gGLManager.fsSetMaxShaderCompilerThreads();

    mFSBatching = true;
    mFSBatchFailed = false;
    sFSBatchObjects.clear();
    mFSPendingObjects.clear();
    mFSPendingPrograms.clear();
    mFSBatchPrograms.clear();
    mFSOptionalPrograms.clear();

    // Submit: every compile and link of the phase goes to the driver without a status query
    const F64 phase_start = LLTimer::getTotalSeconds();
    bool success = load_phase();
    const F64 phase_submitted = LLTimer::getTotalSeconds();
    const size_t phase_programs = mFSPendingPrograms.size();
    const size_t phase_objects = mFSPendingObjects.size();
    const std::string phase_name = mFSBatchPrograms.empty() ? std::string("shared objects") : mFSBatchPrograms.front()->mName;

    // Resolve: nothing below adds new work to the batch
    mFSBatching = false;

    // Shared objects (loadBasicShaders) are checked in submission order. Querying one blocks
    // only until that object is done; the driver keeps compiling the rest meanwhile.
    for (GLuint object : mFSPendingObjects)
    {
        GLint compiled = GL_FALSE;
        glGetShaderiv(object, GL_COMPILE_STATUS, &compiled);
        if (compiled != GL_TRUE)
        {
            success = false;
        }
    }
    const F64 phase_objects_done = LLTimer::getTotalSeconds();
    F64 phase_blocked = 0.0;

    // Programs are finished in the order the driver completes them, so the main thread maps
    // uniforms of finished programs while the driver threads still link the others.
    while (!mFSPendingPrograms.empty())
    {
        bool resolved_any = false;
        for (size_t i = 0; i < mFSPendingPrograms.size();)
        {
            LLGLSLShader* shader = mFSPendingPrograms[i];
            GLint done = GL_FALSE;
            glGetProgramiv(shader->mProgramObject, GL_COMPLETION_STATUS_KHR, &done);
            if (done == GL_TRUE)
            {
                mFSPendingPrograms.erase(mFSPendingPrograms.begin() + i);
                const F64 seen = LLTimer::getTotalSeconds();
                if (!shader->fsResolveShader() && !mFSOptionalPrograms.count(shader))
                {
                    mFSBatchFailed = true;
                }
                fsTimingResolved(shader, seen, LLTimer::getTotalSeconds(), false);
                resolved_any = true;
            }
            else
            {
                ++i;
            }
        }

        if (!resolved_any)
        {
            // Nothing finished yet: wait on the oldest (the link status query blocks)
            LLGLSLShader* shader = mFSPendingPrograms.front();
            mFSPendingPrograms.erase(mFSPendingPrograms.begin());
            const F64 seen = LLTimer::getTotalSeconds();
            if (!shader->fsResolveShader() && !mFSOptionalPrograms.count(shader))
            {
                mFSBatchFailed = true;
            }
            const F64 resolved = LLTimer::getTotalSeconds();
            phase_blocked += resolved - seen;
            // the link status query blocked until the driver finished: count that as its wait
            fsTimingResolved(shader, resolved, resolved, true);
        }
    }

    success = success && !mFSBatchFailed;

    const F64 phase_end = LLTimer::getTotalSeconds();
    mFSPhaseTimings.push_back(llformat("%s (%u programs, %u shared objects): submit %.0f ms, shared objects %.0f ms, programs %.0f ms (blocked %.0f ms)%s",
        phase_name.c_str(), (U32)phase_programs, (U32)phase_objects,
        (phase_submitted - phase_start) * 1000.0, (phase_objects_done - phase_submitted) * 1000.0,
        (phase_end - phase_objects_done) * 1000.0, phase_blocked * 1000.0, success ? "" : ", failed: loaded again"));

    if (!success)
    {
        // Put the phase back to where it started and run it the classic way, so shader level
        // fallback, optional-program handling and the error logs are exactly the original ones
        LL_WARNS("FSShaderLoad") << "Parallel shader compile: a shader in this phase failed; loading the phase again without batching" << LL_ENDL;
        // unload() deletes every shader object attached to the program. The shared objects of
        // earlier phases (objects/indexedTextureV.glsl, lighting/..., the basic shaders) stay in
        // mVertexShaderObjects/mFragmentShaderObjects and are attached again by the retry, so
        // detach them first: deleting them left dead handles behind, and the retry then failed
        // to link with "No function definition found" (seen on AMD).
        std::set<GLuint> shared_objects;
        for (const auto& entry : mVertexShaderObjects)
        {
            shared_objects.insert(entry.second);
        }
        for (const auto& entry : mFragmentShaderObjects)
        {
            shared_objects.insert(entry.second);
        }
        for (GLuint object : sFSBatchObjects) // the programs' own objects too, not only the shared ones
        {
            shared_objects.erase(object); // compiled in this phase: deleted below, compiled again
        }
        for (LLGLSLShader* shader : mFSBatchPrograms)
        {
            if (shader->mProgramObject)
            {
                GLuint attached[1024];
                GLsizei count = 0;
                glGetAttachedShaders(shader->mProgramObject, 1024, &count, attached);
                for (GLsizei i = 0; i < count; ++i)
                {
                    if (shared_objects.count(attached[i]))
                    {
                        glDetachShader(shader->mProgramObject, attached[i]);
                    }
                }
            }
        }
        for (GLuint object : mFSPendingObjects)
        {
            glDeleteShader(object);
        }
        for (LLGLSLShader* shader : mFSBatchPrograms)
        {
            shader->unload();
        }
        ++mFSBatchRetries;
        mFSPendingObjects.clear();
        mFSBatchPrograms.clear();
        sFSBatchObjects.clear();
        mFSBatchFailed = false;
        return load_phase();
    }

    mFSPendingObjects.clear();
    mFSBatchPrograms.clear();
    sFSBatchObjects.clear();
    return true;
}

void LLShaderMgr::fsAddPendingProgram(LLGLSLShader* shader)
{
    mFSPendingPrograms.push_back(shader);
    fsTimingSubmitted(shader);
}

void LLShaderMgr::fsForgetPendingProgram(LLGLSLShader* shader)
{
    mFSPendingPrograms.erase(std::remove(mFSPendingPrograms.begin(), mFSPendingPrograms.end(), shader), mFSPendingPrograms.end());
}

bool LLShaderMgr::fsResolvePendingProgram(LLGLSLShader* shader)
{
    // A program used before the end of its batch (e.g. bound to set a sampler uniform)
    fsForgetPendingProgram(shader);
    const bool batching = mFSBatching;
    mFSBatching = false;
    const bool success = shader->fsResolveShader();
    const F64 resolved = LLTimer::getTotalSeconds();
    fsTimingResolved(shader, resolved, resolved, true); // used before its batch ended: it waited for the driver
    mFSBatching = batching;
    if (!success && !mFSOptionalPrograms.count(shader))
    {
        mFSBatchFailed = true;
    }
    return success;
}

bool LLShaderMgr::fsCreateOptional(LLGLSLShader* shader)
{
    if (mFSBatching)
    {
        mFSOptionalPrograms.insert(shader);
    }
    return shader->createShader();
}

bool LLShaderMgr::fsFinishOptional(LLGLSLShader* shader)
{
    if (shader->fsIsPending())
    {
        fsResolvePendingProgram(shader);
    }
    mFSOptionalPrograms.erase(shader); // built again after this, it is a program like the others
    return shader->isComplete();
}

void LLShaderMgr::fsNoteProgramCreated(LLGLSLShader* shader, bool from_cache)
{
    if (from_cache)
    {
        ++mFSProgramsCached;
    }
    else
    {
        ++mFSProgramsCompiled;
    }

    if (mFSBatching && std::find(mFSBatchPrograms.begin(), mFSBatchPrograms.end(), shader) == mFSBatchPrograms.end())
    {
        mFSBatchPrograms.push_back(shader);
    }
}

void LLShaderMgr::fsBeginLoadStats(bool parallel_requested)
{
    mFSParallelRequested = parallel_requested;
    mFSProgramsCompiled = 0;
    mFSProgramsCached = 0;
    mFSProgramsReused = 0;
    mFSProgramsNotReused = 0;
    mFSCacheLoadSeconds = 0.0;
    mFSTimingOpen.clear();
    mFSTimings.clear();
    mFSPhaseTimings.clear();
    mFSObjectsCompiled = 0;
    mFSBatchRetries = 0;
    mFSProgramRetries = 0;
    mFSLoadStart = LLTimer::getTotalSeconds();
}

void LLShaderMgr::fsEndLoadStats()
{
    const F64 seconds = LLTimer::getTotalSeconds() - mFSLoadStart;
    mFSCacheIndexDirtySince = 0.0; // setShaders has just written the index (persistShaderCacheMetadata)

    // Global defines reach every program's hash, so a changed one makes every program miss the
    // binary cache. Name them, so a full recompile can be traced to the setting behind it.
    std::string changed;
    if (!mFSLastGlobalDefines.empty())
    {
        const LLGLSLShader::defines_map_t& now = LLGLSLShader::sGlobalDefines;
        for (const auto& define : now)
        {
            auto old = mFSLastGlobalDefines.find(define.first);
            if (old == mFSLastGlobalDefines.end())
            {
                changed += " +" + define.first;
            }
            else if (old->second != define.second)
            {
                changed += " " + define.first + "(" + old->second + "->" + define.second + ")";
            }
        }
        for (const auto& define : mFSLastGlobalDefines)
        {
            if (!now.count(define.first))
            {
                changed += " -" + define.first;
            }
        }
    }
    mFSLastGlobalDefines = LLGLSLShader::sGlobalDefines;

    const bool parallel = mFSParallelRequested && gGLManager.mHasParallelShaderCompile;
    // Its own tag: logcontrol.xml keeps ShaderLoading to errors, which hid this line and the batch retries
    // mFSProgramsCached counts the reused programs too (createShader marks both as already linked)
    LL_INFOS("FSShaderLoad") << "Shader load took " << llformat("%.3f", seconds) << " s: "
        << mFSProgramsCompiled << " programs compiled, " << mFSProgramsReused << " kept from the last load ("
        << mFSProgramsNotReused << " not kept: a changed global define or shader class reaches them), "
        << (mFSProgramsCached - mFSProgramsReused) << " loaded from binary cache in " << llformat("%.3f", mFSCacheLoadSeconds) << " s, "
        << mFSObjectsCompiled << " shader objects compiled; parallel compile "
        << (parallel ? "on" : (mFSParallelRequested ? "unavailable" : "off"))
        << ", programs built again on their own " << mFSProgramRetries << ", batch retries " << mFSBatchRetries
        << "; global defines changed:" << (changed.empty() ? std::string(" none") : changed) << LL_ENDL;

    // Where the time went: each batched phase, then the programs that took longest. submit: the main thread
    // reading files and handing the compiles and the link to the driver; driver: from then until the main thread
    // saw it finished (or, "waited", sat blocked on it); resolve: reading its link status and uniforms after.
    for (const std::string& phase : mFSPhaseTimings)
    {
        FS_STATS("FSShaderLoad") << "Shader load phase " << phase << LL_ENDL;
    }
    if (!mFSTimings.empty())
    {
        std::vector<FSProgramTiming> slowest = mFSTimings;
        std::sort(slowest.begin(), slowest.end(), [](const FSProgramTiming& a, const FSProgramTiming& b)
        {
            return a.mSubmitMs + a.mWaitMs + a.mResolveMs > b.mSubmitMs + b.mWaitMs + b.mResolveMs;
        });
        F64 submit_total = 0.0;
        F64 resolve_total = 0.0;
        for (const FSProgramTiming& timing : mFSTimings)
        {
            submit_total += timing.mSubmitMs;
            resolve_total += timing.mResolveMs;
        }
        std::string list;
        for (size_t i = 0; i < slowest.size() && i < 10; ++i)
        {
            const FSProgramTiming& timing = slowest[i];
            list += llformat("%s%s (submit %.0f, driver %.0f%s, resolve %.0f)", i ? "; " : " ", timing.mName.c_str(),
                timing.mSubmitMs, timing.mWaitMs, timing.mWaited ? " waited" : "", timing.mResolveMs);
        }
        FS_STATS("FSShaderLoad") << "Shader load, " << mFSTimings.size() << " batched programs: main thread submit "
            << llformat("%.0f", submit_total) << " ms and resolve " << llformat("%.0f", resolve_total)
            << " ms in all; slowest, ms:" << list << LL_ENDL;
    }
    mFSTimingOpen.clear();
    mFSTimings.clear();
    mFSPhaseTimings.clear();
}

// LLShaderMgr::attachShaderFeatures(), hasShadows: true when the program can't be built.
bool fsAttachShadowFadeFails(LLGLSLShader* shader)
{
    // Smooth sun shadow fade: its helpers, compiled with the basic shaders while the
    // global define is set (LLViewerShaderMgr::loadBasicShaders)
    if (LLGLSLShader::sGlobalDefines.count("FS_SHADOW_EDGE_FADE") && !shader->attachFragmentObject("deferred/fsShadowFadeF.glsl"))
    {
        return true;
    }
    return false;
}

// LLShaderMgr::attachShaderFeatures(), the water fog's helpers: true when the program can't be built.
bool fsAttachFogFails(LLGLSLShader* shader)
{
    // Height fog, used by applySkyAndWaterFog and the haze pass, compiled with the
    // basic shaders while the global define is set (LLViewerShaderMgr::loadBasicShaders)
    if (LLGLSLShader::sGlobalDefines.count("FS_HEIGHT_FOG") && !shader->attachFragmentObject("deferred/fsHeightFogF.glsl"))
    {
        return true;
    }

    // FSRenderAerialPerspectiveLUT: the haze from the main view's table, used by the haze pass and
    // the forward alpha in place of applySkyAndWaterFog's haze (LLViewerShaderMgr::loadBasicShaders)
    if (LLGLSLShader::sGlobalDefines.count("FS_AERIAL_LUT") && !shader->attachFragmentObject("deferred/fsAerialPerspectiveF.glsl"))
    {
        return true;
    }

    // Weather: the haze, applied by the forward alpha shaders under FS_WEATHER (fsWeatherHazeF.glsl), while the
    // weather is loaded (LLViewerShaderMgr::loadBasicShaders)
    if (LLGLSLShader::sGlobalDefines.count("FS_WEATHER") && !shader->attachFragmentObject("deferred/fsWeatherHazeF.glsl"))
    {
        return true;
    }
    return false;
}

// LLShaderMgr::loadShaderFile(): true when the object joins the open batch, its compile status read later.
bool LLShaderMgr::fsBatchShaderObject(GLenum error, GLuint ret)
{
    // Parallel shader compile: inside a batch the compile status is read later
    // (fsRunBatched), so the driver can keep compiling while we submit more work
    if (error == GL_NO_ERROR && ret && mFSBatching)
    {
        mFSPendingObjects.push_back(ret);
        sFSBatchObjects.push_back(ret);
        return true;
    }
    return false;
}

// Shader reload reuse (FSPerfShaderReuse)
namespace
{
    // Global defines that reach every program, whatever shared objects it links: the ones fsAddGlobalShaderDefines
    // puts into every shader object, the ones fsAddFeatureShaderCode and fsAddDiffuseLookupLod inject code for, and
    // the ones that decide
    // whether fsAttachShadowFadeFails and fsAttachFogFails link an object. A new global
    // define used that way must be added here, or a program could keep a build from before it changed.
    const char* const FS_REUSE_ALWAYS[] = {
        "RIGGED_PRECISE_MATH", "SKIN_PRECISE", "REVERSE_Z", "FS_WEATHER",
        "FS_SKIN_SSS", "FS_FOLIAGE", "FS_ALPHA_COVERAGE", "FS_JITTER_LOD_BIAS",
        "FS_SHADOW_EDGE_FADE", "FS_HEIGHT_FOG", "FS_AERIAL_LUT",
    };

    // LLGLSLShader::hash() without the global defines: what a kept program is found by
    LLUUID fs_reuse_key(const LLGLSLShader* shader)
    {
        HBXXH128 hash_obj;
        hash_obj.update(shader->mName);
        hash_obj.update(&shader->mShaderGroup, sizeof(shader->mShaderGroup));
        hash_obj.update(&shader->mShaderLevel, sizeof(shader->mShaderLevel));
        for (const auto& file : shader->mShaderFiles)
        {
            hash_obj.update(file.first);
            hash_obj.update(&file.second, sizeof(GLenum));
        }
        for (const auto& define : shader->mDefines)
        {
            hash_obj.update(define.first);
            hash_obj.update(define.second);
        }
        hash_obj.update(&shader->mFeatures, sizeof(LLShaderFeatures));
        const U8 norm_hdr = LLRender::sGBufferNormHDR ? 1 : 0;
        hash_obj.update(&norm_hdr, sizeof(norm_hdr));
        hash_obj.update(gGLManager.mGLVendor);
        hash_obj.update(gGLManager.mGLRenderer);
        hash_obj.update(gGLManager.mGLVersionString);
        hash_obj.update(gGLManager.mDriverVersionVendorString);
        return hash_obj.digest();
    }
}

// setShaders, with the GL context on this thread, before the old programs are unloaded and before the shared
// shader object maps are cleared. LLGLSLShader::sGlobalDefines still holds what the old programs were built with.
void LLShaderMgr::fsRetireProgramsForReuse(bool enabled, const LLUUID& source_version)
{
    // Edited shader files (or the setting off): nothing kept may be used again. The reuse key leaves the
    // sources out, so this check is what keeps a program from outliving an edit of its files.
    // Leftovers of a load that didn't finish were built with other global defines than the snapshot taken below
    fsDeleteRetiredPrograms();
    if (!enabled || source_version != mFSReuseSourceVersion)
    {
        mFSFileWords.clear();
    }
    mFSReuseSourceVersion = source_version;
    if (!enabled)
    {
        mFSObjectPath.clear();
        mFSObjectPathByName.clear();
        mFSKeptPrograms.clear();
        return;
    }

    // The shader objects by handle, to name what each program linked (the program's own files are among them)
    std::map<GLuint, std::string> shared;
    for (const auto& entry : mVertexShaderObjects)
    {
        shared[entry.second] = entry.first;
    }
    for (const auto& entry : mFragmentShaderObjects)
    {
        shared[entry.second] = entry.first;
    }

    for (LLGLSLShader* shader : LLGLSLShader::sInstances)
    {
        // A program still waiting in a batch, or one never hashed, is unloaded as before
        if (!shader->mProgramObject || shader->fsIsPending() || shader->mShaderHash.isNull())
        {
            continue;
        }
        FSRetiredProgram retired;
        retired.mProgram = shader->mProgramObject;

        // A linked program keeps working without its shader objects. Detach them now and delete them: the
        // shared ones (basic shaders) are compiled again by the reload, and unload() below would otherwise
        // have deleted them along with the program.
        GLuint attached[1024];
        GLsizei count = 0;
        glGetAttachedShaders(retired.mProgram, 1024, &count, attached);
        // What is attached names everything it linked only when it was compiled by the last load. A program kept by
        // that load, or loaded from the binary cache, gets the vertex objects attached again all the same
        // (attachVertexObject) and no fragment ones: read as the whole list, those let a changed define that only
        // the fragment objects test go unnoticed, and the program was kept with the old one.
        auto kept = mFSKeptPrograms.find(retired.mProgram);
        const bool compiled = kept == mFSKeptPrograms.end() && !shader->mUsingBinaryProgram && count > 0;
        if (kept != mFSKeptPrograms.end())
        {
            retired.mSharedFiles = kept->second.mSharedFiles;
            retired.mFilesUnknown = kept->second.mFilesUnknown;
        }
        else if (!compiled)
        {
            retired.mFilesUnknown = true;
        }
        for (GLsizei i = 0; i < count; ++i)
        {
            auto name = shared.find(attached[i]);
            if (compiled && name != shared.end())
            {
                auto path = mFSObjectPath.find(attached[i]);
                retired.mSharedFiles.emplace_back(name->second, path != mFSObjectPath.end() ? path->second : std::string());
            }
            glDetachShader(retired.mProgram, attached[i]);
            glDeleteShader(attached[i]); // still attached to another program: deleted when that one lets go
        }

        const LLUUID key = fs_reuse_key(shader);
        auto old = mFSRetiredPrograms.find(key);
        if (old != mFSRetiredPrograms.end())
        {
            glDeleteProgram(old->second.mProgram); // two programs with one key: keep the newer
        }
        mFSRetiredPrograms[key] = std::move(retired);
        shader->mProgramObject = 0; // unload() leaves the GL program alone now
    }
    mFSKeptPrograms.clear(); // every program is retired or unloaded now
    mFSRetiredGlobals = LLGLSLShader::sGlobalDefines;
    mFSChangedGlobalsKnown = false;
    // the objects of the load that follows are noted afresh
    mFSObjectPath.clear();
    mFSObjectPathByName.clear();
}

void LLShaderMgr::fsNoteObjectFile(const std::string& name, const std::string& path, GLuint object)
{
    mFSObjectPath[object] = path;
    mFSObjectPathByName[name] = path;
}

void LLShaderMgr::fsDeleteRetiredPrograms()
{
    for (const auto& retired : mFSRetiredPrograms)
    {
        glDeleteProgram(retired.second.mProgram);
    }
    mFSRetiredPrograms.clear();
    mFSChangedGlobals.clear();
    mFSChangedGlobalsKnown = false;
}

// The words (identifiers) in a shared object's files, at every shader class it could have been read from: a
// global define its source tests is among them. Read once per shader source version.
const std::vector<std::string>& LLShaderMgr::fsFileWords(const std::string& name)
{
    auto found = mFSFileWords.find(name);
    if (found != mFSFileWords.end())
    {
        return found->second;
    }
    std::vector<std::string>& words = mFSFileWords[name];
    const std::string file = name.substr(0, name.find('#')); // FS_GDD_SKIN_OBJECT: the key carries its permutation
    std::set<std::string> unique;
    for (S32 gpu_class = 1; gpu_class <= 3; ++gpu_class)
    {
        const std::string path = getShaderDirPrefix() + std::to_string(gpu_class) + gDirUtilp->getDirDelimiter() + file;
        llifstream in(path.c_str());
        if (!in.is_open())
        {
            continue;
        }
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        size_t i = 0;
        while (i < text.size())
        {
            const char ch = text[i];
            if (isalpha((unsigned char)ch) || ch == '_')
            {
                size_t j = i + 1;
                while (j < text.size() && (isalnum((unsigned char)text[j]) || text[j] == '_'))
                {
                    ++j;
                }
                unique.insert(text.substr(i, j - i));
                i = j;
            }
            else
            {
                ++i;
            }
        }
    }
    words.assign(unique.begin(), unique.end()); // sorted
    return words;
}

// Whether something that changed since the kept program was built can reach it: one of its shader objects is now
// read from another file (another shader class), or a global define that changed reaches it
bool LLShaderMgr::fsGlobalsReach(const FSRetiredProgram& retired)
{
    for (const auto& file : retired.mSharedFiles)
    {
        // Objects of this load so far: the shared ones (loadBasicShaders runs first). The program's own files
        // aren't compiled yet; they follow from its key. A name another program read at another class reads as
        // changed, which only costs a compile.
        auto now = mFSObjectPathByName.find(file.first);
        if (now != mFSObjectPathByName.end() && now->second != file.second)
        {
            return true;
        }
    }

    if (!mFSChangedGlobalsKnown)
    {
        mFSChangedGlobalsKnown = true;
        mFSChangedGlobals.clear();
        const LLGLSLShader::defines_map_t& now = LLGLSLShader::sGlobalDefines;
        for (const auto& define : now)
        {
            auto old = mFSRetiredGlobals.find(define.first);
            if (old == mFSRetiredGlobals.end() || old->second != define.second)
            {
                mFSChangedGlobals.push_back(define.first);
            }
        }
        for (const auto& define : mFSRetiredGlobals)
        {
            if (!now.count(define.first))
            {
                mFSChangedGlobals.push_back(define.first);
            }
        }
    }
    if (retired.mFilesUnknown && !mFSChangedGlobals.empty())
    {
        return true; // as the full program hash would: any changed global define
    }
    for (const std::string& define : mFSChangedGlobals)
    {
        for (const char* always : FS_REUSE_ALWAYS)
        {
            if (define == always)
            {
                return true;
            }
        }
        for (const auto& file : retired.mSharedFiles)
        {
            const std::vector<std::string>& words = fsFileWords(file.first);
            if (std::binary_search(words.begin(), words.end(), define))
            {
                return true;
            }
        }
    }
    return false;
}

// LLGLSLShader::createShader(), after the hash and the new empty program: true when shader->mProgramObject is
// linked already (kept from the last load, or loaded from the binary cache), so nothing is compiled or linked.
bool LLShaderMgr::fsReuseOrLoadCached(LLGLSLShader* shader)
{
    fsTimingStart(shader);
    if (!mFSRetiredPrograms.empty() && shader->mProgramObject)
    {
        auto retired = mFSRetiredPrograms.find(fs_reuse_key(shader));
        if (retired != mFSRetiredPrograms.end())
        {
            if (!fsGlobalsReach(retired->second))
            {
                // Same name, files, defines, features, G-buffer format and driver as a program of the last load,
                // from the same shader files, and no changed global define reaches it: compiling again would give
                // the same program. mapAttributes and mapUniforms run as for a binary cache hit, which sets the
                // samplers again; the C++ uniform caches start empty, so every other value is sent again at its
                // first use.
                glDeleteProgram(shader->mProgramObject); // the empty program createShader just made
                shader->mProgramObject = retired->second.mProgram;
                mFSKeptPrograms[shader->mProgramObject] = std::move(retired->second);
                mFSRetiredPrograms.erase(retired);
                ++mFSProgramsReused;
                return true;
            }
            ++mFSProgramsNotReused; // left for fsDeleteRetiredPrograms
        }
    }

    const F64 start = LLTimer::getTotalSeconds();
    const bool loaded = loadCachedProgramBinary(shader);
    mFSCacheLoadSeconds += LLTimer::getTotalSeconds() - start;
    return loaded;
}

// ---- shader load timing ----

void LLShaderMgr::fsTimingStart(const LLGLSLShader* shader)
{
    FSProgramTiming& timing = mFSTimingOpen[shader];
    timing = FSProgramTiming();
    timing.mName = shader->mName;
    timing.mStart = LLTimer::getTotalSeconds();
}

void LLShaderMgr::fsTimingSubmitted(const LLGLSLShader* shader)
{
    auto open = mFSTimingOpen.find(shader);
    if (open != mFSTimingOpen.end())
    {
        open->second.mSubmitted = LLTimer::getTotalSeconds();
        open->second.mSubmitMs = (F32)((open->second.mSubmitted - open->second.mStart) * 1000.0);
    }
}

// done: when the main thread saw the driver had finished it (or began waiting for it); resolved: after its link
// status and uniforms were read
void LLShaderMgr::fsTimingResolved(const LLGLSLShader* shader, F64 done, F64 resolved, bool waited)
{
    auto open = mFSTimingOpen.find(shader);
    if (open == mFSTimingOpen.end() || open->second.mSubmitted <= 0.0)
    {
        return;
    }
    FSProgramTiming timing = open->second;
    mFSTimingOpen.erase(open);
    timing.mWaitMs = (F32)((done - timing.mSubmitted) * 1000.0);
    timing.mResolveMs = (F32)((resolved - done) * 1000.0);
    timing.mWaited = waited;
    mFSTimings.push_back(timing);
}
