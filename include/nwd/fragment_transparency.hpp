#pragma once
#include <nwd/fragment_display.hpp>

namespace nwd {
// Inputs for the transparency query only. Each entry describes an external
// viewer appearance by its standard material transparency (true if > 0).
// nullopt is an explicitly empty slot. An omitted viewer table is unknown.
struct FragmentViewer {
  std::span<const std::optional<bool>> indexed;
  std::optional<bool> highlight;
  bool combine_highlight = false;
};

enum class TransparencySource {
  primitive_filter, indexed, highlight, shape, replacement, protein_cache,
  viewer_unavailable, text_unavailable, protein_evaluation
};
struct FragmentTransparency {
  TransparencySource source;
  std::optional<bool> transparent; // empty when runtime inputs are missing
  bool shape_transparent;         // saved shape word, bit 0
  bool material_transparent;      // selected standard material
  std::optional<bool> protein_cache;
  std::optional<Id> viewer_slot;   // zero-based request, even if unavailable
  std::optional<bool> can_combine_highlight;
  bool appearance_replaced;       // whole-appearance selection changed
};
struct TransparencyOptions {
  MetadataRegistry profile = MetadataRegistry::manage_2026;
  bool use_protein = false;
  std::optional<FragmentViewer> viewer;
};
// Read-only. The profile selects query behavior, independent of file version.
// No active external rendering plug-in is assumed. The project overload
// resolves the loaded NWF appearance, retaining the original shape bit.
FragmentTransparency fragment_transparency(const Model &, Id instance,
                                             TransparencyOptions = {});
FragmentTransparency fragment_transparency(const Project &, Id node,
                                             Id instance,
                                             TransparencyOptions = {});
} // namespace nwd
