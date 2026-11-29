#pragma once
#include "diagnostics/replay_session.h"

/* Super Metroid's Gameplay Diagnostics descriptor for the shared recorder.
 * Host-only diagnostics: never part of guest saves or rollback state. */
extern const SnesReplaySessionGame kSmReplaySession;
struct SmViewport;
/* Records the raster viewport; during playback, applies the recorded one. */
void SmReplayViewport(struct SmViewport *view);
