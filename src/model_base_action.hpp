#pragma once
#include "transform_evaluation.hpp"

namespace nwd {
struct Model;
struct NwfReference;
namespace detail {
struct TaggedAffineTransform {
  std::array<double, 16> matrix;
  uint32_t flags = 0;
};
enum class AffineInversePath {
  inactive,
  translation,
  transpose,
  matrix_identity,
  cofactors,
  lu
};
struct TaggedAffineInverse {
  TaggedAffineTransform transform;
  AffineInversePath path = AffineInversePath::inactive;
};
// Explicit affine runtime operations, not general Matrix4 operations. Inactive
// components can remain zero/unmaterialized; use GetAffine semantics to obtain
// a canonical matrix. A rotation tag trusts A^T even for a malformed rotation.
TaggedAffineInverse inverse_tagged_affine(const TaggedAffineTransform &);
// Native MultRightAffine corresponds to next * current in column convention.
// The new affine operand has the constructor's flag word 23. Neither operand
// is evaluated here; the caller controls that separate operation.
TaggedAffineTransform
append_affine_transform(const TaggedAffineTransform &,
                        const std::array<double, 16> &next);
struct PreparedModelBaseAction {
  EvaluatedTransform evaluated_old;
  TaggedAffineInverse inverse_old;
  TaggedAffineTransform composed;
  EvaluatedTransform delta;
  std::array<double, 16> stored_base;
  bool update_required = false;
  bool orientation_hint = false;
};
// Prepare the proven Action2 producer sequence. Does not execute element
// callbacks or mutate the source model. stored_base is old if delta flags0,
// otherwise the unmodified new affine, exactly the producer's final assignment.
PreparedModelBaseAction
prepare_model_base_action(const std::array<double, 16> &old_base,
                          const std::array<double, 16> &new_base,
                          bool orientation_hint = false);
struct ReferenceBaseAction {
  PreparedModelBaseAction action;
  uint32_t input_units = 0, output_units = 0;
};
// Ordinary serialized NWF references (runtime relative=false). Unit selection
// uses the existing verified loading stage; no metric-world placement implied.
ReferenceBaseAction prepare_reference_base_action(const Model &,
                                                  const NwfReference &,
                                                  uint32_t parent_units);
} // namespace detail
} // namespace nwd
