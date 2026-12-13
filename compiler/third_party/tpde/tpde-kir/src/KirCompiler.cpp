// SPDX-FileCopyrightText: 2025 Contributors to TPDE <https://tpde.org>
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#include "tpde-kir/KirCompiler.hpp"

#include <memory>

#include "x64/KirCompilerX64.hpp"

namespace tpde_kir {

KirCompiler::~KirCompiler() = default;

std::unique_ptr<KirCompiler> KirCompiler::create() {
  return x64::create_compiler();
}

} // namespace tpde_kir
