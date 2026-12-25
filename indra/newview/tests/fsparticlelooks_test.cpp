/**
 * @file fsparticlelooks_test.cpp
 * @brief Tests for the list of particle textures drawn as chains and ropes (fsparticlelooks.cpp).
 */

#include "../llviewerprecompiledheaders.h"

#include "../test/lltut.h"

#include "../fsparticlelooks.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace tut
{
    static const LLUUID CHAIN_ID("4cde01ac-4279-2742-71e1-47ff81cc3529");
    static const LLUUID ROPE_ID("9a342cda-d62a-ae1f-fc32-a77a24a85d73");
    static const LLUUID OTHER_ID("3f1c1b0e-8a2d-4f7e-9b55-2c6a1d0e9f10");

    static std::string entry(const std::string& id, const std::string& look, const std::string& thickness)
    {
        return "<key>" + id + "</key><map><key>look</key><string>" + look + "</string>" +
               (thickness.empty() ? "" : "<key>thickness</key>" + thickness) + "</map>";
    }

    struct fsparticlelooks_data
    {
        std::filesystem::path mDir;
        std::string mShipped;
        std::string mUser;

        fsparticlelooks_data()
        {
            mDir = std::filesystem::temp_directory_path() / ("fsparticlelooks_" + LLUUID::generateNewID().asString());
            std::filesystem::create_directories(mDir);
            mShipped = (std::filesystem::path(__FILE__).parent_path().parent_path() / "app_settings" / "fs_particle_looks.xml").string();
            mUser = (mDir / "user.xml").string();
        }
        ~fsparticlelooks_data() { std::filesystem::remove_all(mDir); }

        void writeUser(const std::string& text) { std::ofstream(mUser, std::ios::binary) << text; }
        void writeUserMap(const std::string& entries) { writeUser("<?xml version=\"1.0\"?><llsd><map>" + entries + "</map></llsd>"); }
        std::string readUser()
        {
            std::ifstream in(mUser, std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
    };
    typedef test_group<fsparticlelooks_data> fsparticlelooks_group;
    typedef fsparticlelooks_group::object fsparticlelooks_object;
    tut::fsparticlelooks_group fsparticlelooks_testgroup("fsparticlelooks");

    template<> template<> void fsparticlelooks_object::test<1>()
    {
        set_test_name("the shipped list");
        FSParticleLooks looks;
        looks.load(mShipped, mUser);
        ensure("chain", looks.find(CHAIN_ID).look == FSParticleLook::CHAIN);
        ensure("rope", looks.find(ROPE_ID).look == FSParticleLook::ROPE);
        ensure("another texture", looks.find(OTHER_ID).look == FSParticleLook::NORMAL);
        ensure_equals("the rope is as thick as the chain", looks.find(ROPE_ID).thickness, looks.find(CHAIN_ID).thickness);
        ensure("the invisible leash stays invisible",
               looks.find(LLUUID("bd7d7770-39c2-d4c8-e371-0342ecf20921")).look == FSParticleLook::NORMAL);
    }

    template<> template<> void fsparticlelooks_object::test<2>()
    {
        set_test_name("the user's entry wins");
        writeUserMap(entry(CHAIN_ID.asString(), "rope", "<real>0.5</real>"));
        FSParticleLooks looks;
        looks.load(mShipped, mUser);
        ensure("rope", looks.find(CHAIN_ID).look == FSParticleLook::ROPE);
        ensure_equals("thickness", looks.find(CHAIN_ID).thickness, 0.5f);
    }

    template<> template<> void fsparticlelooks_object::test<3>()
    {
        set_test_name("normal switches a shipped entry off");
        writeUserMap(entry(CHAIN_ID.asString(), "normal", ""));
        FSParticleLooks looks;
        looks.load(mShipped, mUser);
        ensure("off", looks.find(CHAIN_ID).look == FSParticleLook::NORMAL);
        ensure("the other stays", looks.find(ROPE_ID).look == FSParticleLook::ROPE);
    }

    template<> template<> void fsparticlelooks_object::test<4>()
    {
        set_test_name("entries that make no sense are skipped");
        const char* ids[] = { "00000000-0000-0000-0000-00000000000a", "00000000-0000-0000-0000-00000000000b",
                              "00000000-0000-0000-0000-00000000000c", "00000000-0000-0000-0000-00000000000d" };
        writeUserMap(entry("not-a-uuid", "chain", "") + entry(LLUUID::null.asString(), "chain", "") + entry(ids[0], "beam", "") +
                     entry(ids[1], "chain", "<real>0</real>") + entry(ids[2], "chain", "<real>9</real>") +
                     entry(ids[3], "chain", "<string>abc</string>") + entry(OTHER_ID.asString(), "hex", "<integer>2</integer>"));
        FSParticleLooks looks;
        looks.load(mShipped, mUser);
        for (const char* id : ids) ensure(id, looks.find(LLUUID(id)).look == FSParticleLook::NORMAL);
        ensure("no texture", looks.find(LLUUID::null).look == FSParticleLook::NORMAL);
        ensure("the good one", looks.find(OTHER_ID).look == FSParticleLook::HEX);
        ensure_equals("a whole number will do", looks.find(OTHER_ID).thickness, 2.f);
    }

    template<> template<> void fsparticlelooks_object::test<5>()
    {
        set_test_name("a first choice is saved");
        FSParticleLooks looks;
        looks.load(mShipped, mUser);
        ensure("saved", looks.choose(OTHER_ID, FSParticleLook::CHAIN));
        FSParticleLooks again;
        again.load(mShipped, mUser);
        ensure("kept", again.find(OTHER_ID).look == FSParticleLook::CHAIN);
        ensure_equals("as thick as the shipped ones", again.find(OTHER_ID).thickness, again.find(CHAIN_ID).thickness);
        ensure("the shipped ones too", again.find(ROPE_ID).look == FSParticleLook::ROPE);
        ensure("nothing left beside it", std::distance(std::filesystem::directory_iterator(mDir), {}) == 1);
        for (FSParticleLook look : { FSParticleLook::ROPE, FSParticleLook::HEX, FSParticleLook::NORMAL })
        {
            ensure("another choice", looks.choose(OTHER_ID, look));
            again.load(mShipped, mUser);
            ensure("kept as well", again.find(OTHER_ID).look == look);
        }
    }

    template<> template<> void fsparticlelooks_object::test<6>()
    {
        set_test_name("a broken file is left alone");
        writeUser("not llsd");
        FSParticleLooks looks;
        looks.load(mShipped, mUser);
        ensure("the shipped list works", looks.find(CHAIN_ID).look == FSParticleLook::CHAIN);
        ensure("not saved", !looks.choose(OTHER_ID, FSParticleLook::ROPE));
        ensure("but chosen", looks.find(OTHER_ID).look == FSParticleLook::ROPE);
        ensure_equals("unchanged", readUser(), "not llsd");
    }

    template<> template<> void fsparticlelooks_object::test<7>()
    {
        set_test_name("a choice keeps the thickness and the rest of the file");
        writeUserMap(entry(CHAIN_ID.asString(), "rope", "<real>0.5</real>") + entry(OTHER_ID.asString(), "ribbon", ""));
        FSParticleLooks looks;
        looks.load(mShipped, mUser);
        ensure("off", looks.choose(CHAIN_ID, FSParticleLook::NORMAL));
        ensure("on", looks.choose(CHAIN_ID, FSParticleLook::CHAIN));
        ensure("chain", looks.find(CHAIN_ID).look == FSParticleLook::CHAIN);
        ensure_equals("thickness", looks.find(CHAIN_ID).thickness, 0.5f);
        ensure("an entry this version does not know", readUser().find("ribbon") != std::string::npos);
    }

    template<> template<> void fsparticlelooks_object::test<8>()
    {
        set_test_name("a new thickness is saved, within the limits");
        FSParticleLooks looks;
        looks.load(mShipped, mUser);
        const F32 before = looks.find(ROPE_ID).thickness;
        ensure("saved", looks.resize(ROPE_ID, 0.5f));
        FSParticleLooks again;
        again.load(mShipped, mUser);
        ensure_equals("thinner", again.find(ROPE_ID).thickness, 0.5f * before);
        ensure("still a rope", again.find(ROPE_ID).look == FSParticleLook::ROPE);
        looks.resize(ROPE_ID, 0.001f);
        again.load(mShipped, mUser);
        ensure_equals("not too thin to read back", again.find(ROPE_ID).thickness, 0.1f);
        looks.resize(ROPE_ID, 1000.f);
        again.load(mShipped, mUser);
        ensure_equals("nor too thick", again.find(ROPE_ID).thickness, 4.f);
        ensure("no texture", !looks.resize(LLUUID::null, 2.f));
    }

    template<> template<> void fsparticlelooks_object::test<9>()
    {
        set_test_name("a choice made elsewhere meanwhile is kept");
        FSParticleLooks one, two;
        one.load(mShipped, mUser);
        two.load(mShipped, mUser);
        ensure("one", one.choose(OTHER_ID, FSParticleLook::CHAIN));
        ensure("two", two.choose(ROPE_ID, FSParticleLook::NORMAL));
        FSParticleLooks again;
        again.load(mShipped, mUser);
        ensure("the first choice", again.find(OTHER_ID).look == FSParticleLook::CHAIN);
        ensure("the second", again.find(ROPE_ID).look == FSParticleLook::NORMAL);
        writeUser("not llsd");
        ensure("not saved over a file that broke", !two.choose(CHAIN_ID, FSParticleLook::ROPE));
        ensure_equals("unchanged", readUser(), "not llsd");
    }

    template<> template<> void fsparticlelooks_object::test<10>()
    {
        set_test_name("saves handed to another thread");
        std::vector<std::function<void()>> jobs;
        bool takes = true;
        FSParticleLooks looks;
        looks.load(mShipped, mUser);
        looks.setPost([&](std::function<void()> work) { if (takes) jobs.push_back(std::move(work)); return takes; });
        ensure("one", looks.choose(OTHER_ID, FSParticleLook::CHAIN));
        ensure("two", looks.choose(ROPE_ID, FSParticleLook::NORMAL));
        ensure("three", looks.resize(OTHER_ID, 2.f));
        ensure("chosen at once", looks.find(OTHER_ID).look == FSParticleLook::CHAIN);
        ensure("nothing written yet", !std::filesystem::exists(mUser));
        const F32 thickness = looks.find(OTHER_ID).thickness;
        for (const std::function<void()>& job : jobs) job();
        FSParticleLooks again;
        again.load(mShipped, mUser);
        ensure("the first choice", again.find(OTHER_ID).look == FSParticleLook::CHAIN);
        ensure_equals("with the last thickness", again.find(OTHER_ID).thickness, thickness);
        ensure("the second", again.find(ROPE_ID).look == FSParticleLook::NORMAL);
        takes = false;
        ensure("no thread: saved at once", looks.choose(OTHER_ID, FSParticleLook::HEX));
        again.load(mShipped, mUser);
        ensure("there", again.find(OTHER_ID).look == FSParticleLook::HEX);
    }
}
