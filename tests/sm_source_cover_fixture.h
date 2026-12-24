/* The fixture tests/sm_source_cover_fixture.py builds from this build's
 * generated program: the real source certificate and every mod site. */
#pragma once
#include "program_sources.h"

typedef struct SmTestSite { uint32_t pc24; const char *hook; } SmTestSite;
extern const SnesProgramSources kSmTestSources;
extern const SmTestSite kSmTestSites[];
extern const unsigned kSmTestSiteCount;
