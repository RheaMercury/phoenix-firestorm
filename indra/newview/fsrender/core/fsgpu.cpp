/**
 * @file fsgpu.cpp
 * @brief GPU synchronisation and compute dispatch for the fork's render passes (see fsgpu.h).
 *
 * $LicenseInfo:firstyear=2026&license=viewerlgpl$
 * Phoenix Firestorm Viewer Source Code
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

#include "llviewerprecompiledheaders.h"

#include "fsrender/core/fsgpu.h"

#include <algorithm>

#include "llglslshader.h"
#include "llrender.h"

GLbitfield FSGPU::glBarrierBits(U32 read_as)
{
    GLbitfield bits = 0;
    if (read_as & SAMPLED_READ)
    {
        bits |= GL_TEXTURE_FETCH_BARRIER_BIT;
    }
    if (read_as & (IMAGE_READ | IMAGE_WRITE))
    {
        bits |= GL_SHADER_IMAGE_ACCESS_BARRIER_BIT;
    }
    if (read_as & (STORAGE_READ | STORAGE_WRITE))
    {
        bits |= GL_SHADER_STORAGE_BARRIER_BIT;
    }
    if (read_as & ATTACHMENT)
    {
        bits |= GL_FRAMEBUFFER_BARRIER_BIT;
    }
    if (read_as & INDIRECT_READ)
    {
        bits |= GL_COMMAND_BARRIER_BIT;
    }
    if (read_as & VERTEX_READ)
    {
        bits |= GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT;
    }
    if (read_as & INDEX_READ)
    {
        bits |= GL_ELEMENT_ARRAY_BARRIER_BIT;
    }
    if (read_as & UNIFORM_READ)
    {
        bits |= GL_UNIFORM_BARRIER_BIT;
    }
    if (read_as & BUFFER_TRANSFER)
    {
        bits |= GL_BUFFER_UPDATE_BARRIER_BIT;
    }
    if (read_as & TEXTURE_TRANSFER)
    {
        bits |= GL_TEXTURE_UPDATE_BARRIER_BIT;
    }
    if (read_as & PIXEL_TRANSFER)
    {
        bits |= GL_PIXEL_BUFFER_BARRIER_BIT;
    }
    return bits;
}

void FSGPU::barrier(U32 written_as, U32 read_as)
{
    llassert(written_as != NONE);
    const GLbitfield bits = glBarrierBits(read_as);
    if (bits)
    {
        glMemoryBarrier(bits);
    }
}

FSComputePass::FSComputePass(GLuint program)
    : mPrevUnit(gGL.getCurrentTexUnitIndex())
{
    glUseProgram(program);
}

FSComputePass::~FSComputePass()
{
    if (!mEnded)
    {
        restore();
    }
}

void FSComputePass::texture(U32 unit, GLuint texture, GLenum target)
{
    if (unit < LL_NUM_TEXTURE_LAYERS)
    {
        gGL.getTexUnit(unit)->bindManual(target == GL_TEXTURE_3D ? LLTexUnit::TT_TEXTURE_3D : LLTexUnit::TT_TEXTURE, texture);
    }
    else
    {
        glActiveTexture(GL_TEXTURE0 + unit);
        glBindTexture(target, texture);
        glActiveTexture(GL_TEXTURE0 + gGL.getCurrentTexUnitIndex());
    }
    // once per unit and target, however often a loop rebinds it, so restore unbinds each once
    for (const Texture& bound : mTextures)
    {
        if (bound.mUnit == unit && bound.mTarget == target)
        {
            return;
        }
    }
    mTextures.push_back({ unit, target });
}

void FSComputePass::image(U32 binding, GLuint texture, GLenum access, GLenum format, S32 level, bool layered, S32 layer)
{
    glBindImageTexture(binding, texture, level, layered ? GL_TRUE : GL_FALSE, layer, access, format);
    for (Image& bound : mImages)
    {
        if (bound.mBinding == binding)
        {
            bound.mAccess = access;     // unbound with the last access and format, as a raw unbind after it would be
            bound.mFormat = format;
            return;
        }
    }
    mImages.push_back({ binding, access, format });
}

void FSComputePass::storage(U32 binding, GLuint buffer)
{
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, binding, buffer);
    if (std::find(mStorage.begin(), mStorage.end(), binding) == mStorage.end())
    {
        mStorage.push_back(binding);
    }
}

void FSComputePass::dispatch2D(U32 width, U32 height, U32 group_x, U32 group_y)
{
    glDispatchCompute((width + group_x - 1) / group_x, (height + group_y - 1) / group_y, 1);
}

void FSComputePass::dispatch(U32 groups_x, U32 groups_y, U32 groups_z)
{
    glDispatchCompute(groups_x, groups_y, groups_z);
}

void FSComputePass::end(U32 written_as, U32 read_as)
{
    FSGPU::barrier(written_as, read_as);
    restore();
}

void FSComputePass::restore()
{
    mEnded = true;
    for (const Image& image : mImages)
    {
        glBindImageTexture(image.mBinding, 0, 0, GL_FALSE, 0, image.mAccess, image.mFormat);
    }
    for (U32 binding : mStorage)
    {
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, binding, 0);
    }
    bool tracked = false;
    for (const Texture& texture : mTextures)
    {
        if (texture.mUnit < LL_NUM_TEXTURE_LAYERS)
        {
            gGL.getTexUnit(texture.mUnit)->unbind(texture.mTarget == GL_TEXTURE_3D ? LLTexUnit::TT_TEXTURE_3D : LLTexUnit::TT_TEXTURE);
            tracked = true;
        }
        else
        {
            glActiveTexture(GL_TEXTURE0 + texture.mUnit);
            glBindTexture(texture.mTarget, 0);
            glActiveTexture(GL_TEXTURE0 + gGL.getCurrentTexUnitIndex());
        }
    }
    if (tracked)
    {
        gGL.getTexUnit(mPrevUnit)->activate();
    }
    glUseProgram(LLGLSLShader::sCurBoundShader);
}
