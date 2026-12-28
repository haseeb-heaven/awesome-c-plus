/* Single translation unit for stb_image (JPEG decode only) behind the
 * fc_image C ABI.  The SDK vendors stb_image.h under third_party/stb; the
 * build compiles this file once and links the object into cplus-browser. */
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_NO_HDR
#define STBI_NO_PIC
#define STBI_NO_PNM
#include "stb_image.h"
