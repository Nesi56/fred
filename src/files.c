/* Project files: safe paths, text extraction and ranked search (BM25). */
#include "files.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_FILES 5000
#define MAX_FILE (32u << 20)   /* bytes on disk */
#define MAX_TEXT (8u << 20)    /* text kept from one file */
#define MAX_SCAN (96u << 20)   /* text read in one search */

static char *cache_root;
void files_cache_dir(const char *dir) { free(cache_root); cache_root = xstrdup(dir); make_dirs(dir); }

