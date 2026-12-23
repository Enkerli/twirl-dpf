# The suite library, as every MTILT Suite piece reads it

`SuiteLibrary.hpp` is a byte-identical copy of mtilt-suite's
`packages/library/native/SuiteLibrary.hpp`: where the suite library and the
takes live on each platform (and wherever the musicker moved them). Twirl's
Keep (`../TwirlKeep.hpp`) writes there. CI checks the copy still matches;
when it doesn't, copy the suite's over.
