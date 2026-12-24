#pragma once
typedef struct Handle Handle;          /* declared by its typedef alone */
typedef struct Image_ Image;           /* by a typedef of another name */
struct Reader { struct Source* from; }; /* by a member's type alone */
struct Reader* openReader(struct Session* of, Handle** out); /* by a parameter's */
