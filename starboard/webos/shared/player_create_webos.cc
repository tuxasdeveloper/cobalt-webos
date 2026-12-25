// SPDX-License-Identifier: Apache-2.0
//
// SbPlayerCreate() with the player backend that the platform was built for.
//
// Upstream's player_create.cc checks the parameters and always creates a
// FilterBasedPlayerWorkerHandler. Compile it here with that name standing for
// the webOS handler, so that the checks stay upstream's and need no patch.
#include "starboard/shared/starboard/player/filter/filter_based_player_worker_handler.h"

#if defined(SB_WEBOS_GMP)
#include "starboard/webos/shared/player_worker_handler_gmp.h"
#define FilterBasedPlayerWorkerHandler GmpPlayerWorkerHandler
#endif

#include "starboard/shared/starboard/player/player_create.cc"
