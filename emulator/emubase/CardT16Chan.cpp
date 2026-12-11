/*  This file is part of NEONBTL.
    NEONBTL is free software: you can redistribute it and/or modify it under the terms
of the GNU Lesser General Public License as published by the Free Software Foundation,
either version 3 of the License, or (at your option) any later version.
    NEONBTL is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
See the GNU Lesser General Public License for more details.
    You should have received a copy of the GNU Lesser General Public License along with
NEONBTL. If not, see <http://www.gnu.org/licenses/>. */

// CardT16Chan.cpp -- NEONBTL-NG: the ARGON service channel (registers v3: 161534 XTX, 161536 XRX). This is the SAME portable C
// code as the card firmware (neon-sw/t16-card/src/chan.c), compiled here as C++ so that the emulator and the card behave
// identically. Specification: docs/ai/research/t16-channel.md, ADR-0173. No precompiled header (plain C code).

#define LIBXMP_STATIC
#include "../t16/src/chan.c"
#include "../t16/src/svc_play.c"
#include "../t16/src/t16mem.c"
#include "../t16/src/psheap.c"
#include "../t16/src/synth.c"
#include "../t16/src/svc_midi.c"
#include "../t16/src/svc_gen.c"
#include "../t16/src/svc_net.c"
#include "../t16/src/svc_sfx.c"
#include "../t16/src/snd.c"
