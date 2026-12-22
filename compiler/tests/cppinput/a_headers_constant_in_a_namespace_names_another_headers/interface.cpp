#include "interface.h"
namespace app::ui {
static Side side = DEFAULT_SIDE;
float width() { return side == RIGHT_SIDE ? COLUMN + MARGIN : 0.0f; }
}
