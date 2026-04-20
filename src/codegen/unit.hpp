/*
 * Rail Programming Language
 * Copyright (c) Code-76
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at:
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * This file is part of the official Rail Programming Language rolling-release
 * distribution maintained under the rail-lang organization.
 * Repository: https://github.com/rail-lang/rail
 * Website: https://rail-lang.xyz
 */

/*
 * Overview:
 *   Lightweight code generation unit helpers for structuring emitted IR and build artifacts.
 *
 * Notes:
 *   - This comment block is documentation-only and does not affect runtime behavior.
 *   - Functional semantics are intentionally preserved while improving maintainability.
 */

#pragma once

/*
 * Internal helper guide:
 *   - Defines per-compilation-unit structures used by the code generation subsystem.
 *   - Comments here explain ownership and lifetime assumptions that are easy to forget during refactors.
 *   - Keeping these helpers documented reduces the chance of subtle IR emission regressions.
 */

#include "rail/codegen/codegen.hpp"
#include "rail/core/diagnostic.hpp"
