/* An integer given to an enumeration where C converts it: SDL3's X11 driver keeps its window's pending operations as
   bits of an anonymous enumeration, `data->pending_operation |= X11_PENDING_OP_MOVE;`, `&= ~X11_PENDING_OP_MOVE;`,
   which C reads as `x = x | v`, the int converted back to the enumeration as on assignment, and its pen events give a
   Uint32 to the event's SDL_EventType, `event.pproximity.type = event_type;`, and stdbool.h's false, 0, to an
   SDL_FullscreenOp, `SDL_UpdateFullscreenMode(window, false, false)`. kpp, as C++, asks for the cast ("a value of type
   int32 does not convert to the enumeration __anon... without a cast"), which the conversion wrote for a value of C's
   own integer types, not of a typedef of a system header's (stdint.h's uint32_t), nor for true and false or a compound
   assignment. */
#include <stdbool.h>
#include <stdint.h>

typedef uint32_t Uint32;

typedef enum
{
  EVENT_FIRST = 0x100,
  EVENT_PEN_IN = 0x200,
  EVENT_PEN_OUT
} EventType;

struct window
{
  enum
  {
    OP_NONE = 0x00,
    OP_MOVE = 0x01,
    OP_RESIZE = 0x02
  } pending;
  EventType last;
};

static void note(struct window *w, Uint32 type)
{
  w->last = type;
}

static int is_out(EventType type)
{
  return type == EVENT_PEN_OUT;
}

typedef enum
{
  FULLSCREEN_LEAVE = 0,
  FULLSCREEN_ENTER
} FullscreenOp;

static int entering(FullscreenOp op)
{
  return op == FULLSCREEN_ENTER;
}

int main(void)
{
  struct window window = { OP_NONE, EVENT_FIRST };
  struct window *data = &window;
  Uint32 out = EVENT_PEN_OUT;
  EventType step = EVENT_FIRST;
  data->pending |= OP_MOVE;
  data->pending |= OP_RESIZE;
  data->pending &= ~OP_MOVE;
  window.pending ^= OP_MOVE;
  step += 0x100;
  note(data, out);
  return window.pending == (OP_MOVE | OP_RESIZE) && is_out(out) && data->last == EVENT_PEN_OUT && step == EVENT_PEN_IN &&
         entering(true) && !entering(false) ? 0 : 1;
}
