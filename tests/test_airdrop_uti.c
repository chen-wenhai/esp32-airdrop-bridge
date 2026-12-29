#include "airdrop_uti.h"

#include <stdio.h>
#include <string.h>

static int failures;

#define CHECK(condition)                                                                         \
    do {                                                                                         \
        if (!(condition)) {                                                                      \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);                          \
            ++failures;                                                                          \
        }                                                                                        \
    } while (0)

static void expect_uti(const char *name, const char *expected)
{
    if (strcmp(airdrop_uti_for_file_name(name), expected) != 0) {
        printf("FAIL uti(%s): got %s expected %s\n", name ? name : "(null)",
               airdrop_uti_for_file_name(name), expected);
        ++failures;
    }
}

int main(void)
{
    expect_uti("photo.png", "public.png");
    expect_uti("photo.JPG", "public.jpeg");
    expect_uti("photo.jpeg", "public.jpeg");
    expect_uti("photo.jpe", "public.jpeg");
    expect_uti("photo.heic", "public.heic");
    expect_uti("photo.heif", "public.heif");
    expect_uti("anim.gif", "com.compuserve.gif");
    expect_uti("clip.MP4", "public.mpeg-4");
    expect_uti("clip.mov", "com.apple.quicktime-movie");
    expect_uti("clip.avi", "public.avi");
    expect_uti("clip.mkv", "org.matroska.mkv");
    expect_uti("clip.webm", "org.webmproject.webm");
    expect_uti("audio.mp3", "public.mp3");
    expect_uti("audio.m4a", "public.mpeg-4-audio");
    expect_uti("audio.wav", "com.microsoft.waveform-audio");
    expect_uti("audio.aiff", "public.aiff-audio");
    expect_uti("audio.flac", "org.xiph.flac");
    expect_uti("doc.pdf", "com.adobe.pdf");
    expect_uti("notes.txt", "public.plain-text");
    expect_uti("readme.md", "net.daringfireball.markdown");
    expect_uti("data.csv", "public.comma-separated-values-text");
    expect_uti("data.json", "public.json");
    expect_uti("page.html", "public.html");
    expect_uti("page.svg", "public.svg-image");
    expect_uti("archive.zip", "public.zip-archive");
    expect_uti("archive.tar", "public.tar-archive");
    expect_uti("archive.gz", "org.gnu.gnu-zip-archive");
    expect_uti("archive.7z", "org.7-zip.7-zip-archive");
    expect_uti("archive.rar", "com.rarlab.rar-archive");
    expect_uti("book.epub", "org.idpf.epub-container");
    expect_uti("report.docx", "org.openxmlformats.wordprocessingml.document");
    expect_uti("sheet.xlsx", "org.openxmlformats.spreadsheetml.sheet");
    expect_uti("slides.pptx", "org.openxmlformats.presentationml.presentation");
    expect_uti("legacy.doc", "com.microsoft.word.doc");
    expect_uti("legacy.xls", "com.microsoft.excel.xls");
    expect_uti("legacy.ppt", "com.microsoft.powerpoint.ppt");
    expect_uti("file.name.with.dots.PNG", "public.png");
    expect_uti("file.with.trailing.dot.", "public.data");
    expect_uti("no-extension", "public.data");
    expect_uti(".hidden", "public.data");
    expect_uti("..png", "public.png");
    expect_uti("weird.unknown-type", "public.data");
    expect_uti(NULL, "public.data");
    expect_uti("", "public.data");
    // A dot in a directory name must not select the file type.
    expect_uti("dir.jpeg/file", "public.data");
    expect_uti("dir.jpeg\\file", "public.data");
    expect_uti("dir.jpeg/report.pdf", "com.adobe.pdf");

    CHECK(strcmp(airdrop_uti_for_extension("png"), "public.png") == 0);
    CHECK(strcmp(airdrop_uti_for_extension(".PNG"), "public.png") == 0);
    CHECK(strcmp(airdrop_uti_for_extension("...jpeg"), "public.jpeg") == 0);
    CHECK(strcmp(airdrop_uti_for_extension(""), "public.data") == 0);
    CHECK(strcmp(airdrop_uti_for_extension(NULL), "public.data") == 0);
    CHECK(strcmp(airdrop_uti_for_extension("pngx"), "public.data") == 0);
    CHECK(strcmp(airdrop_uti_for_extension("p"), "public.data") == 0);
    if (failures != 0) {
        printf("airdrop_uti: %d failure(s)\n", failures);
        return 1;
    }
    printf("airdrop_uti: all checks passed\n");
    return 0;
}
