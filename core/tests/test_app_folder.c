/*
 * tests/test_app_folder.c — asmdbg's folder (base/app_folder.h) inside and outside a package.
 */
#include "base/app_folder.h"

#include "base/process.h"
#include "tests/check.h"

int main(void) {
    Arena arena;
    arena_init(&arena, 4096);
    Str local = STR_LIT("C:\\Users\\ana\\AppData\\Local");
    CHECK_STR(app_folder_in(&arena, local, (Str){ 0 }), STR_LIT("C:\\Users\\ana\\AppData\\Local\\asmdbg"));
    CHECK_STR(app_folder_in(&arena, local, STR_LIT("asmdbg.IDE_05ngezdymarje")),
              STR_LIT("C:\\Users\\ana\\AppData\\Local\\Packages\\asmdbg.IDE_05ngezdymarje"
                      "\\LocalCache\\Local\\asmdbg"));
    /* this test is not packaged; without LOCALAPPDATA the folder comes from the user's */
    process_set_environment_variable(STR_LIT("LOCALAPPDATA"), STR_LIT("D:/dados/"));
    CHECK_STR(app_folder(&arena), STR_LIT("D:\\dados\\asmdbg"));
    process_set_environment_variable(STR_LIT("LOCALAPPDATA"), STR_LIT(""));
    process_set_environment_variable(STR_LIT("USERPROFILE"), STR_LIT("D:\\ana"));
    CHECK_STR(app_folder(&arena), STR_LIT("D:\\ana\\AppData\\Local\\asmdbg"));
    arena_free(&arena);
    return check_exit_code();
}
