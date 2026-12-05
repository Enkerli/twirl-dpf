/*
 * The CLAP entry clap-wrapper links into each format (TwirlGlue.cpp has the rest).
 */

#include <clap/clap.h>

extern bool twirl_entry_init(const char* path);
extern void twirl_entry_deinit();
extern const void* twirl_entry_get_factory(const char* id);

extern "C"
{
const CLAP_EXPORT clap_plugin_entry_t clap_entry = {
    CLAP_VERSION, twirl_entry_init, twirl_entry_deinit, twirl_entry_get_factory,
};
}
