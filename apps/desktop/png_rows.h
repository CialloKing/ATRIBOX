#pragma once

#include <png.h>

#ifdef __cplusplus
extern "C"
#endif
    int WritePngRows(png_structp png, png_infop info, void* output, png_rw_ptr writeBytes, png_uint_32 width,
                     png_uint_32 height, png_uint_32 start, png_uint_32 rows, png_const_bytep pixels,
                     size_t stride);
