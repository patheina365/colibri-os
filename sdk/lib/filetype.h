/* Colibri SDK -- inside: the types of files. Their table lives in the file reader (reader/types.c); a
   program gets it once (file_types_use) and matches the endings itself, which needs no file. */
#pragma once
#include "colibri.h"
void file_types_use(const char *table, size_t n);         /* lines "id TAB group TAB name TAB endings" */
const CFileType *file_type_by_name(const char *name);     /* by the ending (or the whole name); 0 = none */
const CFileType *file_type_by_id(const char *id);         /* also "data", "text", "empty"; 0 = none */
