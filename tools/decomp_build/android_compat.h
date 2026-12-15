#pragma once
#define remove wwhd_bionic_stdio_remove
#include <stdio.h>
#include <cstdio>
#include <stdlib.h>
#include <cstdlib>
#undef remove
#include <string.h>
#include <strings.h>
#undef bzero
#undef bcopy
