/* An integer given to an enumeration: SDL_mixer's opus decoder passes its int whence to `SDL_SeekIO(io, offset,
   whence)`, whose parameter is an SDL_IOWhence. C converts it as it is; kpp, as C++, asks for the cast that says it
   is meant, a literal's too, so the conversion writes the conversion C makes, `(io_whence)whence`, at a call's
   argument, an initialization, an assignment and a return. The enumeration's own enumerators are left as they are,
   and so is a conditional choosing between them (zlib's `return last ? finish_started : need_more;`), which kpp
   types as the enumeration; another enumeration's get the cast. */
typedef enum io_whence { IO_SEEK_SET, IO_SEEK_CUR, IO_SEEK_END } io_whence;
typedef enum other { OTHER_FIRST, OTHER_SECOND } other;

static int seek_to(io_whence whence)
{
  return (int)whence * 10;
}

static int seek_by(int whence)
{
  return seek_to(whence);
}

static io_whence last(void)
{
  return 2;
}

static io_whence from_int(int i)
{
  return i;
}

int main(void)
{
  int i = 1;
  io_whence w = 2;
  io_whence start = IO_SEEK_SET;
  io_whence second = OTHER_SECOND;
  io_whence chosen = i ? IO_SEEK_END : IO_SEEK_CUR;
  io_whence mixed = i ? IO_SEEK_END : 0;
  if (seek_by(1) != 10 || seek_to(w) != 20 || seek_to(IO_SEEK_CUR) != 10)
    return 1;
  w = i;
  if (w != IO_SEEK_CUR || last() != IO_SEEK_END || from_int(0) != start || second != IO_SEEK_CUR)
    return 2;
  if (chosen != IO_SEEK_END || mixed != IO_SEEK_END)
    return 3;
  return 0;
}
