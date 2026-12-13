// SPDX-FileCopyrightText: 2025 Contributors to TPDE <https://tpde.org>
//
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
#pragma once

#include <memory>

#include "tpde-kir/KirCompiler.hpp"

namespace tpde_kir::x64 {

std::unique_ptr<KirCompiler> create_compiler();

} // namespace tpde_kir::x64
