#include "png_rows.h"

static void PNGCBAPI NoFlush(png_structp png)
{
    // 文件由调用方在完整写入后提交。
    (void)png;
}

int WritePngRows(png_structp png, png_infop info, void* output, png_rw_ptr writeBytes, png_uint_32 width,
                 png_uint_32 height, png_uint_32 start, png_uint_32 rows, png_const_bytep pixels,
                 size_t stride)
{
    // 将 libpng 的错误跳转留在 C 调用内，不跨过图像或输出文件的 C++ 析构。
    if (setjmp(png_jmpbuf(png)))
    {
        return 0;
    }
    if (!start)
    {
        png_set_write_fn(png, output, writeBytes, NoFlush);
        png_set_user_limits(png, width, height);
        png_set_IHDR(png, info, width, height, 8, PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE,
                     PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
        png_set_compression_level(png, 3);
        png_write_info(png, info);
    }
    for (png_uint_32 row = 0; row < rows; ++row)
    {
        png_write_row(png, pixels + row * stride);
    }
    if (start + rows == height)
    {
        png_write_end(png, info);
    }
    return 1;
}
