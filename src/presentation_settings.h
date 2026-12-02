#pragma once
#include "sm_video.h"
#include "desktop/settings_mod.h"
#include "widescreen_mod.h"

const struct RecompLauncherCModProvider *SmPresentationSettings(SmVideoSettings *, const char *);
const SnesWidescreenMod *SmWidescreenDeclaration(void);
