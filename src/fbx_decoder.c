// Compile the decoder privately as C so applications can link their own ufbx.
#define UFBX_STATIC
#define UFBX_NO_STDIO
#define UFBX_NO_GEOMETRY_CACHE
#define UFBX_NO_SCENE_EVALUATION
#define UFBX_NO_SKINNING_EVALUATION
#define UFBX_NO_SUBDIVISION
#ifdef _MSC_VER
#pragma warning(push, 0)
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "ufbx/ufbx.c"
#ifdef _MSC_VER
#pragma warning(pop)
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

ufbx_scene *nwd_fbx_read(const ufbx_stream *stream, const ufbx_load_opts *opts,
                         char *message, size_t size) {
  ufbx_error error = {0};
  ufbx_scene *scene = ufbx_load_stream(stream, opts, &error);
  if (!scene)
    ufbx_format_error(message, size, &error);
  return scene;
}
void nwd_fbx_free(ufbx_scene *scene) { ufbx_free_scene(scene); }

// Content can be propagated by the decoder using a path match. Test the
// actual DOM payload before exposing it as local to a specific Video.
bool nwd_fbx_local_content(const ufbx_dom_node *node) {
  if (!node)
    return false;
  ufbx_blob_list parts = ufbx_dom_as_blob_list(ufbx_dom_find(node, "Content"));
  for (size_t i = 0; i < parts.count; ++i)
    if (parts.data[i].size)
      return true;
  return false;
}
