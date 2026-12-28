/**
 * @file fsparticlechainmenu.cpp
 * @brief Particle chains: the menu that chooses what a picked stream is drawn as
 *
 * $LicenseInfo:firstyear=2026:license=fsviewerlgpl$
 * Phoenix Firestorm Viewer Source Code
 * Copyright (C) 2026, Trish
 * Copyright (C) 2026, RheaMercury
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

#include "fsparticlechainmenu.h"

#include "fsrender/geometry/fsparticlechains.h"
#include "llcallbacklist.h"
#include "llmenugl.h"
#include "lltoolpie.h"
#include "lluictrlfactory.h"
#include "llviewercontrol.h"
#include "llviewermenu.h"

namespace
{
    LLUUID pickedTexture()
    {
        return FSParticleChains::instance().streamTexture(LLToolPie::getInstance()->getPick().mParticleSourceID);
    }

    FSParticleLook lookParameter(const LLSD& userdata)
    {
        const std::string look = userdata.asString();
        return look == "chain" ? FSParticleLook::CHAIN : look == "hex" ? FSParticleLook::HEX : look == "rope" ? FSParticleLook::ROPE : FSParticleLook::NORMAL;
    }

    // With the setting off everything is drawn as particles
    FSParticleLook pickedLook()
    {
        return gSavedSettings.getBOOL("FSRenderParticleChains") ? FSParticleChains::instance().looks().find(pickedTexture()).look
                                                                : FSParticleLook::NORMAL;
    }

    void drawAs(const LLSD& userdata)
    {
        const LLUUID texture = pickedTexture();
        if (texture.notNull())
        {
            const FSParticleLook look = lookParameter(userdata);
            FSParticleChains::instance().looks(true).choose(texture, look);
            if (look != FSParticleLook::NORMAL)
            {
                gSavedSettings.setBOOL("FSRenderParticleChains", true);
            }
        }
    }

    void showMenu()
    {
        static LLHandle<LLView> handle;
        LLContextMenu* menu = static_cast<LLContextMenu*>(handle.get());
        if (!menu && gMenuHolder)
        {
            menu = LLUICtrlFactory::createFromFile<LLContextMenu>("menu_fs_particle_chain.xml", gMenuHolder,
                                                                  LLViewerMenuHolderGL::child_registry_t::instance());
            if (menu)
            {
                handle = menu->getHandle();
            }
        }
        if (menu)
        {
            S32 x, y;
            LLUI::getInstance()->getMousePositionScreen(&x, &y);
            menu->show(x, y);
        }
    }
}

bool fs_enable_draw_particles_as()
{
    return pickedTexture().notNull();
}

void fs_register_particle_chain_menu()
{
    LLUICtrl::CommitCallbackRegistry::Registrar& commit = LLUICtrl::CommitCallbackRegistry::currentRegistrar();
    LLUICtrl::EnableCallbackRegistry::Registrar& enable = LLUICtrl::EnableCallbackRegistry::currentRegistrar();

    // Shown from the idle loop: a pie menu closes every menu right after its slice was clicked
    commit.add("Particle.ShowDrawAs", [](LLUICtrl*, const LLSD&) { doOnIdleOneTime(&showMenu); });
    commit.add("Particle.DrawAs", [](LLUICtrl*, const LLSD& userdata) { drawAs(userdata); });
    // Parameter: what to multiply the thickness by
    commit.add("Particle.Resize", [](LLUICtrl*, const LLSD& userdata)
               { FSParticleChains::instance().looks(true).resize(pickedTexture(), (F32)userdata.asReal()); });

    enable.add("Particle.EnableDrawAs", [](LLUICtrl*, const LLSD&) { return fs_enable_draw_particles_as(); });
    enable.add("Particle.CheckDrawAs", [](LLUICtrl*, const LLSD& userdata)
               { return fs_enable_draw_particles_as() && pickedLook() == lookParameter(userdata); });
    enable.add("Particle.EnableResize", [](LLUICtrl*, const LLSD&)
               { return fs_enable_draw_particles_as() && pickedLook() != FSParticleLook::NORMAL; });
}
