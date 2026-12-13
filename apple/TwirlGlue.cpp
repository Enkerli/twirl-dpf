/*
 * Twirl on Apple platforms, through clap-wrapper: DPF's CLAP, with a window.
 *
 * The glue itself is shared (enkerli-dpf/apple/ClapGlue.hpp, the enkerli-dpf
 * submodule, which Consort and GloriArp use too): DPF's CLAP, built here
 * without DPF's UI (TWIRL_APPLE), with the CLAP GUI extension added, which
 * shows Twirl's page (plugins/Twirl/TwirlPageApple.mm) in the host's view: an
 * NSView on macOS, a UIView on the iPad. clap-wrapper then makes the CLAP,
 * VST3, AUv2 and AUv3 out of this one CLAP (apple/CMakeLists.txt).
 *
 * All Twirl has to say is which page and how big it opens. The glue started
 * here, as this file; ClapGlue.hpp keeps its comments on why it is built the
 * way it is (the swapped functions, and DPF re-initialised on each use).
 */

#ifndef TWIRL_APPLE
#define TWIRL_APPLE 1
#endif
#include "TwirlShared.hpp"   // TwirlPageAccess, twirlLastCreated()

#include "ClapGlue.hpp"

struct TwirlGlue : enkerli::dpf::GlueDefaults {
    using Page = TwirlPageAccess;
    static constexpr unsigned width = 1100, height = 720;
    static Page*& lastCreated() { return twirlLastCreated(); }
};

ENKERLI_DPF_GLUE(TwirlGlue, twirl)
