// The commands' traits, which a macro writes, before a callback's forward declaration (OpenTTD's depot_cmd.h).
#pragma once
#include "traits.h"

int CmdBuild(int x);
int CmdRemove(int x);

DEF_TRAIT(1, CmdBuild)
DEF_TRAIT(2, CmdRemove)

void CcBuild(int result, int tile);
