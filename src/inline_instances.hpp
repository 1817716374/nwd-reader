#pragma once
#include <nwd/reader.hpp>
namespace nwd::detail {
// Check the one-to-one correspondence between bound definitions and
// projected instances. Returns the number of shapes without a binding.
size_t validate_inline_instances(const Model &);
} // namespace nwd::detail
