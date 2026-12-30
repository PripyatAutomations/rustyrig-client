// SPDX-License-Identifier: GPL-2.0-only
#include <rrclient/map.providers.h>
#include <assert.h>
#include <string.h>
int main(void) {
   assert(rr_map_provider_count() == RR_MAP_LAYER_PROVIDER_COUNT);
   for (size_t i = 0; i < rr_map_provider_count(); i++) {
      const rr_map_provider_desc_t *p = rr_map_provider_get((rr_map_provider_id_t)i);
      assert(p && p->id == (rr_map_provider_id_t)i);
      assert(p->key && *p->key && p->name && *p->name);
      assert(rr_map_provider_find(p->key) == p);
      for (size_t j = i + 1; j < rr_map_provider_count(); j++)
         assert(strcmp(p->key, rr_map_provider_get((rr_map_provider_id_t)j)->key));
      if (p->minimum_seconds && p->kind != RR_MAP_PROVIDER_STREAM)
         assert(rr_map_provider_refresh_seconds(p->id, 1) >= p->minimum_seconds);
   }
   assert(!rr_map_provider_get(RR_MAP_LAYER_PROVIDER_COUNT));
   assert(!rr_map_provider_find("missing"));
   assert(!rr_map_provider_find(NULL));
   assert(rr_map_provider_refresh_seconds(RR_MAP_LAYER_APRS, 3) == 0);
   assert(rr_map_provider_refresh_seconds(RR_MAP_LAYER_REPEATERS, 10) == 3600);
   assert(rr_map_provider_refresh_seconds(RR_MAP_LAYER_REPEATERS, 0) == 86400);
   assert(rr_map_provider_refresh_seconds(RR_MAP_LAYER_MAIDENHEAD, 99) == 0);
   assert(rr_map_provider_get(RR_MAP_LAYER_GREYLINE)->adapter_implemented);
   assert(!rr_map_provider_get(RR_MAP_LAYER_GLOTEC)->adapter_implemented);
   assert(!rr_map_provider_get(RR_MAP_LAYER_REPEATERS)->adapter_implemented);
   assert(rr_map_provider_get(RR_MAP_LAYER_POTA_SOTA)->adapter_implemented);
   assert(rr_map_provider_refresh_seconds(RR_MAP_LAYER_POTA_SOTA,1)==300);
   assert(rr_map_provider_get(RR_MAP_LAYER_PSKREPORTER)->adapter_implemented);
   assert(rr_map_provider_refresh_seconds(RR_MAP_LAYER_PSKREPORTER,1)==300);
   const rr_map_provider_id_t nasa[]={
      RR_MAP_LAYER_EONET_OTHER,RR_MAP_LAYER_EONET_FIRES,
      RR_MAP_LAYER_EONET_VOLCANOES,RR_MAP_LAYER_EONET_STORMS,
      RR_MAP_LAYER_EONET_FLOODS,RR_MAP_LAYER_EONET_LANDSLIDES
   };
   for(size_t i=0;i<sizeof(nasa)/sizeof(nasa[0]);i++) {
      const rr_map_provider_desc_t *p=rr_map_provider_get(nasa[i]);
      assert(p && p->adapter_implemented && !p->requires_credentials);
      assert(p->refresh_seconds==3600 && p->minimum_seconds==900);
   }
   return 0;
}
