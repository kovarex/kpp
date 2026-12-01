/* The climates of the first table, as OpenTTD's table/engines.h writes them. */
#define MT(a, f) { a, f }
#define T LandscapeType::Temperate
#define A LandscapeType::Arctic
#define S LandscapeType::Tropic
static const EngineInfo _engine_info[] = {
	MT(1, LandscapeTypes({T      })),
	MT(2, LandscapeTypes({  A,S  })),
};
#undef S
#undef A
#undef T
#undef MT

/* The same names again, for the engine classes of the next. */
#define S EngineClass::Steam
#define A EngineClass::Steam
static const EngineClass _engine_classes[] = { S, EngineClass::Diesel, A };
#undef A
#undef S

/* A name, then a value: the value is a constant, which its uses name. */
#define LIMIT Limits::small
static const int _small_limit = LIMIT;
#undef LIMIT
#define LIMIT 5
static const int _limit = LIMIT;
#undef LIMIT
