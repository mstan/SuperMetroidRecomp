#pragma once
#include "sm_video.h"
#include "desktop/settings_mod.h"
#include "widescreen_mod.h"

/* Settings of features this title does not offer (sm_content.h), put to what
 * they are without the feature. After every load of the settings. */
void SmPresentationLimit(SmVideoSettings *settings);
/* The offered features' settings page; NULL when there is none. */
const struct RecompLauncherCModProvider *SmPresentationSettings(SmVideoSettings *, const char *);
const SnesWidescreenMod *SmWidescreenDeclaration(void);
