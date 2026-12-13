/*
 * Twirl on Apple platforms, through clap-wrapper: DPF's CLAP, with a window.
 *
 * The glue itself is shared with Consort and GloriArp, in music-suite's
 * plugins/enkerli-dpf (apple/ClapGlue.hpp, which explains it): DPF's CLAP (the
 * sound, the parameters, the state, the MIDI), built here without DPF's UI
 * (TWIRL_APPLE), with the CLAP GUI extension added, which shows Twirl's page
 * (TwirlPageApple.mm) in the host's view. This file says which page and how
 * big it opens.
 *
 * Twirl was the first of the three and the glue started here as
 * TwirlGlue.cpp; the shared version is this file's old body, with Twirl's
 * names made parameters. (TwirlPageAccess's uiTakeParamChanges is for DPF's
 * own UI, TwirlUI.cpp, on Linux; the glue uses only attach, detach, resize.)
 */

#ifndef TWIRL_APPLE
#define TWIRL_APPLE 1
#endif
#include "TwirlShared.hpp"

#include "ClapGlue.hpp"

struct TwirlGlue : enkerli::dpf::GlueDefaults {
    using Page = TwirlPageAccess;
    static constexpr unsigned width = 1100, height = 720;
    static Page*& lastCreated() { return twirlLastCreated(); }
};

ENKERLI_DPF_GLUE(TwirlGlue, twirl)
