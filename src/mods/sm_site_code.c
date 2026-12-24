/* sm_site_code.c -- see sm_site_code.h. Extents from recomp/bankXX.cfg. */

#include <stdbool.h>

#include "sm_site_code.h"

const SmSiteCode kSmSiteCode[] = {
  {0x848957, 0x848941, 0x27, "PlmInstr_PickupEquipmentAddXrayShowMessage"},
  {0x848961, 0x848941, 0x27, "PlmInstr_PickupEquipmentAddXrayShowMessage"},
  {0x86EFE0, 0x86EF89, 0x132, "EprojInit_EnemyDeathExplosion"},
  {0x86EFEA, 0x86EF89, 0x132, "EprojInit_EnemyDeathExplosion"},
  {0xA08B93, 0xA08A9E, 0x155, "InitializeEnemies"},
  {0xA09168, 0xA08FD4, 0x195, "EnemyMain"},
  {0xA093D1, 0xA09275, 0x1AE, "SpawnEnemy"},
  {0xA09419, 0xA09275, 0x1AE, "SpawnEnemy"},
  {0xA0A391, 0xA0A306, 0xA9, "ProcessEnemyPowerBombInteraction"},
};
const size_t kSmSiteCodeCount = sizeof(kSmSiteCode) / sizeof(kSmSiteCode[0]);

bool SmSiteCodeCollect(const uint32_t *sites, size_t count, SnesModDataRange *out, size_t *n, size_t cap) {
  bool ok = true;
  for (size_t i = 0; i < count; ++i)
    for (size_t k = 0; k < kSmSiteCodeCount; ++k) {
      if (((sites[i] ^ kSmSiteCode[k].site) & 0x7FFFFFu) != 0) continue;
      bool seen = false;
      for (size_t j = 0; j < *n && !seen; ++j)
        seen = out[j].pc24 == kSmSiteCode[k].pc24 && out[j].length == kSmSiteCode[k].length;
      if (seen) continue;
      if (*n >= cap) { ok = false; continue; }
      out[(*n)++] = (SnesModDataRange){kSmSiteCode[k].pc24, kSmSiteCode[k].length};
    }
  return ok;
}
