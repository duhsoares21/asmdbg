/*
 * analysis/resources.h — resource rules: RES001 and RES002.
 *
 * A constructor is an external function with a prototype that returns a pointer (T*) and
 * whose name (without a _sysv suffix) has a creation verb: Create, Open, Load, New, Alloc,
 * Dup, Clone (or malloc, calloc, realloc, strdup, fopen). A destructor is an external
 * function with a release verb (Destroy, Close, Free, Delete, Release, Unload, Dispose; free,
 * fclose) and a T* parameter.
 *
 * RES001: the pointer a constructor returns (which may be NULL) is dropped, passed as a
 * pointer argument of another external function or used as an address ([rax + k]) before
 * any test or cmp. The value is followed through copies between registers and through moves
 * to and from globals.
 * RES002: a constructor of T* is called in the project and no destructor of T* is. Library
 * shutdown functions documented to destroy every object (MIX_Quit) count as a destructor of
 * each type they list.
 */
#pragma once

#include "analysis/finding.h"
#include "analysis/program.h"
#include "analysis/prototypes.h"

FindingList resources_check(const Program *program, const Prototypes *prototypes);
