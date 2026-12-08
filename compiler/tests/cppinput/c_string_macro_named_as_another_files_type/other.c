/* (types of the names main.c's macros have, as property.c's ALGORITHM) */
typedef struct {
    int nid;
} ALGORITHM;

typedef struct {
    int code;
} FALLBACK;

int other_nid(void)
{
    ALGORITHM a = {7};
    FALLBACK f = {2};
    return a.nid + f.code;
}
