// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/audio.route.model.h>
#include <librustyaxe/json.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

static int find_node(dict *graph, const char *name, const char *factory) {
   long long count = dict_get_llong(graph, "node_count", 0);
   for (int i = 0; i < count; i++) {
      char key[80];
      g_snprintf(key, sizeof(key), "nodes[%d].name", i);
      if (strcmp(dict_get(graph, key, ""), name)) {
         continue;
      }
      g_snprintf(key, sizeof(key), "nodes[%d].factory", i);
      assert(!strcmp(dict_get(graph, key, ""), factory));
      return i;
   }
   return -1;
}

static dict *inspect(const char *launch, int nodes, int links) {
   GError *error = NULL;
   gchar *json = rr_audio_gst_pipeline_inspect(launch, &error);
   if (!json) {
      fprintf(stderr, "Pipeline metadata failed: %s\n", error ? error->message : "unknown");
   }
   assert(json && !error);
   dict *graph = json2dict(json);
   g_free(json);
   assert(graph && dict_get_llong(graph, "node_count", -1) == nodes);
   assert(dict_get_llong(graph, "link_count", -1) == links);
   return graph;
}

int main(void) {
   dict *graph = inspect("fakesrc num-buffers=3 name=src ! fakesink name=sink", 2, 1);
   assert(find_node(graph, "src", "fakesrc") >= 0);
   assert(find_node(graph, "sink", "fakesink") >= 0);
   dict_free(graph);
   graph = inspect("fakesrc name=src ! tee name=t "
      "t. ! queue name=q1 ! fakesink name=s1 "
      "t. ! queue name=q2 ! fakesink name=s2", 6, 5);
   int tee = find_node(graph, "t", "tee");
   assert(tee >= 0);
   const char *pads[2] = {NULL, NULL};
   unsigned seen = 0;
   for (int i = 0; i < 5; i++) {
      char key[80];
      g_snprintf(key, sizeof(key), "links[%d].src", i);
      if (dict_get_llong(graph, key, -1) != tee) {
         continue;
      }
      g_snprintf(key, sizeof(key), "links[%d].src_pad", i);
      assert(seen < 2);
      pads[seen++] = dict_get(graph, key, "");
   }
   assert(seen == 2 && *pads[0] && *pads[1] && strcmp(pads[0], pads[1]));
   assert(!strchr(pads[0], '%') && !strchr(pads[1], '%'));
   dict_free(graph);
   graph = inspect("fakesrc name=src ! identity name=fx ! fakesink name=sink", 3, 2);
   assert(find_node(graph, "fx", "identity") >= 0);
   dict_free(graph);
   graph = inspect("fakesrc name=src ! capsfilter caps=\"audio/x-raw,rate=8000\" name=caps ! fakesink name=sink", 3, 2);
   assert(find_node(graph, "caps", "capsfilter") >= 0);
   dict_free(graph);
   GError *error = NULL;
   assert(!rr_audio_gst_pipeline_inspect("rr-not-a-real-factory", &error) && error);
   g_clear_error(&error);
   assert(!rr_audio_gst_pipeline_inspect("fakesrc nonexistent-property=7 ! fakesink", &error) && error);
   g_clear_error(&error);
   puts("PASS: GTK pipeline topology and concrete pad metadata via fwdsp");
   return 0;
}
