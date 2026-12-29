#pragma once

#include <stddef.h>

// Extension-based AirDrop FileType (UTI) mapping for the Sender's Ask plist.
// These are heuristic public UTI identifiers for the user-facing file types
// this bridge can stage; the module does not inspect file contents and is not
// an Apple uniform type identifier database. Unknown/missing extensions map
// to "public.data".
const char *airdrop_uti_for_file_name(const char *file_name);
const char *airdrop_uti_for_extension(const char *extension);
