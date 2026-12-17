// miniaudio: capture only (WASAPI), no decoding/encoding/engine to keep it small
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_ENGINE
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_NULL
#define MINIAUDIO_IMPLEMENTATION
#undef min
#undef max
#include <miniaudio.h>
