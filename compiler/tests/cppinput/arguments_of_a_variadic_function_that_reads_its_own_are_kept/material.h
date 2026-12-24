#pragma once

struct Material { int links; };

bool linkNodes(Material* material, const char* name, ...);
