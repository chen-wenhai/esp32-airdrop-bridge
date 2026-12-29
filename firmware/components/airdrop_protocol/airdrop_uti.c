#include "airdrop_uti.h"

#include <stdbool.h>
#include <string.h>

typedef struct {
    const char *extension;
    const char *uti;
} uti_mapping_t;

static const uti_mapping_t uti_mappings[] = {
    {"png", "public.png"},
    {"jpg", "public.jpeg"},
    {"jpeg", "public.jpeg"},
    {"jpe", "public.jpeg"},
    {"heic", "public.heic"},
    {"heif", "public.heif"},
    {"gif", "com.compuserve.gif"},
    {"bmp", "com.microsoft.bmp"},
    {"tif", "public.tiff"},
    {"tiff", "public.tiff"},
    {"webp", "org.webmproject.webp"},
    {"svg", "public.svg-image"},
    {"ico", "com.microsoft.ico"},
    {"pdf", "com.adobe.pdf"},
    {"txt", "public.plain-text"},
    {"text", "public.plain-text"},
    {"md", "net.daringfireball.markdown"},
    {"markdown", "net.daringfireball.markdown"},
    {"rtf", "public.rtf"},
    {"csv", "public.comma-separated-values-text"},
    {"json", "public.json"},
    {"xml", "public.xml"},
    {"html", "public.html"},
    {"htm", "public.html"},
    {"css", "public.css"},
    {"zip", "public.zip-archive"},
    {"gz", "org.gnu.gnu-zip-archive"},
    {"gzip", "org.gnu.gnu-zip-archive"},
    {"tar", "public.tar-archive"},
    {"7z", "org.7-zip.7-zip-archive"},
    {"rar", "com.rarlab.rar-archive"},
    {"mp4", "public.mpeg-4"},
    {"m4v", "com.apple.m4v-video"},
    {"mov", "com.apple.quicktime-movie"},
    {"avi", "public.avi"},
    {"mkv", "org.matroska.mkv"},
    {"webm", "org.webmproject.webm"},
    {"mpg", "public.mpeg"},
    {"mpeg", "public.mpeg"},
    {"mp3", "public.mp3"},
    {"m4a", "public.mpeg-4-audio"},
    {"wav", "com.microsoft.waveform-audio"},
    {"aif", "public.aiff-audio"},
    {"aiff", "public.aiff-audio"},
    {"aac", "public.aac-audio"},
    {"flac", "org.xiph.flac"},
    {"epub", "org.idpf.epub-container"},
    {"doc", "com.microsoft.word.doc"},
    {"docx", "org.openxmlformats.wordprocessingml.document"},
    {"xls", "com.microsoft.excel.xls"},
    {"xlsx", "org.openxmlformats.spreadsheetml.sheet"},
    {"ppt", "com.microsoft.powerpoint.ppt"},
    {"pptx", "org.openxmlformats.presentationml.presentation"},
};

static bool extension_equal(const char *left, size_t left_length, const char *right)
{
    if (right == NULL) {
        return false;
    }
    size_t position = 0;
    while (position < left_length && right[position] != '\0') {
        unsigned char a = (unsigned char)left[position];
        unsigned char b = (unsigned char)right[position];
        if (a >= 'A' && a <= 'Z') {
            a = (unsigned char)(a + ('a' - 'A'));
        }
        if (b >= 'A' && b <= 'Z') {
            b = (unsigned char)(b + ('a' - 'A'));
        }
        if (a != b) {
            return false;
        }
        ++position;
    }
    return position == left_length && right[position] == '\0';
}

const char *airdrop_uti_for_extension(const char *extension)
{
    if (extension == NULL) {
        return "public.data";
    }
    while (*extension == '.') {
        ++extension;
    }
    const size_t length = strlen(extension);
    if (length == 0) {
        return "public.data";
    }
    for (size_t i = 0; i < sizeof(uti_mappings) / sizeof(uti_mappings[0]); ++i) {
        if (extension_equal(extension, length, uti_mappings[i].extension)) {
            return uti_mappings[i].uti;
        }
    }
    return "public.data";
}

const char *airdrop_uti_for_file_name(const char *file_name)
{
    if (file_name == NULL) {
        return "public.data";
    }
    const char *dot = NULL;
    for (const char *cursor = file_name; *cursor != '\0'; ++cursor) {
        if (*cursor == '/' || *cursor == '\\') {
            dot = NULL;
            continue;
        }
        if (*cursor == '.') {
            dot = cursor;
        }
    }
    if (dot == NULL || dot == file_name || dot[1] == '\0') {
        return "public.data";
    }
    return airdrop_uti_for_extension(dot + 1);
}
