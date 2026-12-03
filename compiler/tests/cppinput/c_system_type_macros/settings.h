/* A header of the library's that names X11's Bool without including X11's headers, which the files that include it
   include first (SDL3's xsettings-client.h, `typedef Bool (*XSettingsWatchFunc) (...)`): it holds here as it does in
   them, for the parse too, which reads the declaration of settled as the one main.c defines, and removes it. */
typedef Bool (*settled_function)(int value);
Bool settled(int value);
