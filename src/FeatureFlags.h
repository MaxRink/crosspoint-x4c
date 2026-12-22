#pragma once

// Private feature switches default off. Builds that enable a feature define it
// to 1 in build_flags; gen_i18n.py reads the same defaults before deciding
// which strings are live for a build.
#ifndef CROSSPOINT_TRAVEL_VIEW
#define CROSSPOINT_TRAVEL_VIEW 0
#endif
