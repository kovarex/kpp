/* A macro whose body is nothing but uses of macros that are nothing is nothing too, as C expands it: SDL_mutex.h's
   `#define SDL_GUARDED_BY(x) SDL_THREAD_ANNOTATION_ATTRIBUTE__(guarded_by(x))`, whose attribute macro is nothing
   without SDL_THREAD_SAFETY_ANALYSIS, and SDL_syssensor.h's `#define _guarded SDL_GUARDED_BY(SDL_sensor_lock)` after a
   member's declarator, which the parse took for a second name ("expected ';' after declaration"). A name defined
   several times is nothing where each of its definitions is: SDL_sysjoystick.h, SDL_syssensor.h and SDL_gamepad.c
   each define a `_guarded` of their own lock, and #undef it at their end. */
#define ANNOTATION__(x)
#define NO_ANNOTATION
#define GUARDED_BY(x) ANNOTATION__(guarded_by(x)) NO_ANNOTATION
#define ACQUIRE(x) ANNOTATION__(acquire_capability(x))

struct Lock
{
  int held;
};
static struct Lock sensor_lock, joystick_lock;

#define _guarded GUARDED_BY(sensor_lock)
struct Sensor
{
  int id _guarded;
  int count _guarded;
};
#undef _guarded

#define _guarded GUARDED_BY(joystick_lock)
struct Joystick
{
  int buttons _guarded;
};
#undef _guarded

static void lock_sensors(void) ACQUIRE(sensor_lock);

static void lock_sensors(void)
{
  sensor_lock.held = 1;
}

int main(void)
{
  struct Sensor sensor = {1, 2};
  struct Joystick joystick = {3};
  lock_sensors();
  return sensor.id + sensor.count + joystick.buttons - 6 + sensor_lock.held - 1 + joystick_lock.held;
}
