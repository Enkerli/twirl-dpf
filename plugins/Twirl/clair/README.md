# Clair (a copy)

`Clair.hpp` is a copy of mtilt-suite's `packages/clair/cpp/Clair.hpp`: Clair EP, a sample-free electric
piano (Alex's kit of 2026-12-22, CC0, `LICENSE` here), in C++. It plays Twirl's Clair sound pack in the
engine (`../TwirlEngine.hpp`), as the page's inlined copy of the same voice plays it in a browser.

Copied rather than fetched, because a build here can have Twirl's page and nothing else of the suite. CI
checks this copy against the suite's (`.github/workflows/ci.yml`); to update it, copy the suite's file
over this one.
