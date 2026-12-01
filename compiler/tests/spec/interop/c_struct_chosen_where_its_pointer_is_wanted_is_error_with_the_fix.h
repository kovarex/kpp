typedef struct ZChoiceGuid { unsigned long a; unsigned short b, c; unsigned char d[8]; } ZChoiceGuid;
extern const ZChoiceGuid ZCHOICE_Roaming;
extern const ZChoiceGuid ZCHOICE_Local;
int zChoiceFolder(const ZChoiceGuid* id);
