#pragma once

enum {
  FLAG_RENDER = (1 << 0),
  FLAG_ONLINE = (1 << 3),
  FLAG_OFFLINE = (1 << 4),
};

#define FLAG_ANY (FLAG_ONLINE | FLAG_OFFLINE)
