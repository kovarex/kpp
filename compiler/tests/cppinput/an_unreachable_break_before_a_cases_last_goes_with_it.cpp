// cppinput: a `break;` right before the `break;` that ends a case, which C++ never reaches (Blender's
// draw_cache_extract_mesh.cc: `created_vbos[i] = extract_edge_factor(mr); break; break;`), ends the case as well: both
// go, in a case's statements and as the last of its block, where the first stayed, kpp's "every case ends with a
// break: remove `break;`". A break that is not right before the last (a loop's, an if's) stays.
int pick(int k)
{
  int r = 0;
  switch (k) {
    case 1:
      r = 1;
      break;
      break;
    case 2: {
      r = 2;
      if (k == 2)
        break;
      r = 3;
      break;
      break;
    }
    default:
      for (int i = 0; i < 3; ++i)
        if (i == 1)
          break;
      r = 4;
      break;
  }
  return r;
}

int main()
{
  if (pick(1) != 1 || pick(2) != 2 || pick(3) != 4)
    return 1;
  return 0;
}
