// SPDX-FileCopyrightText: 2025 Contributors to TPDE <https://tpde.org>
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#include "tpde-kir/KirCompiler.hpp"

#include <memory>

#include "x64/KirCompilerX64.hpp"

namespace tpde_kir {

KirCompiler::~KirCompiler() = default;

std::unique_ptr<KirCompiler> KirCompiler::create(Target target) {
  switch (target) {
  case Target::x86_64_linux: return x64::create_compiler();
  case Target::x86_64_windows_msvc: return x64::create_compiler_coff(false); // kpp
  case Target::x86_64_windows_gnu: return x64::create_compiler_coff(true);
  }
  return nullptr;
}

} // namespace tpde_kir
