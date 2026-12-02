#pragma once
#include "sm_video.h"
#include "recomp_launcher.h"
#include "widescreen_mod.h"

const RecompLauncherCModProvider *SmModsProvider(SmVideoSettings *settings,
                                               const char *config_path);
const SnesWidescreenMod *SmWidescreenDeclaration(void);
