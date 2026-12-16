/*
 * docs/sources.c — the pinned documentation sources.
 *
 * The same list as asmdbg/docs/sources.py while the Python version exists; tests/
 * test_core_docs.py compares the two field by field. A new version of a source means a new
 * URL and SHA-256 here (and a check that its importer still reads it).
 */
#include "docs/sources.h"

/* Repositories pinned at one commit; each file below is pinned again by its SHA-256. */
static const char SDK_API[] =
    "https://raw.githubusercontent.com/MicrosoftDocs/"
    "sdk-api/656e9656bfaef34dd29cd7ee9e1146aec17e924c/";
static const char WIN32_DOCS[] =
    "https://raw.githubusercontent.com/MicrosoftDocs/"
    "win32/bc82a65f74ef2c4f2f44a3d7db5f7cfebfdc3583/";
static const char MS_DOS[] =
    "https://raw.githubusercontent.com/microsoft/"
    "MS-DOS/2d04cacc5322951f187bb17e017c12920ac8ebe2/";
static const char RBIL[] = "https://www.cs.cmu.edu/~ralf/interrupt-list/";

static const DocsSourceFile WIN32_FILES[] = {
    { SDK_API, "sdk-api-src/content/winuser/nf-winuser-registerclassexw.md",
      "0b78a0206983a66f84f908f7641d44cfbdbd792d90fb75eb6383e07c189b8488" },
    { SDK_API, "sdk-api-src/content/winuser/nf-winuser-createwindowexw.md",
      "21516b00dd64d099cb4635b85b0166e08206d982f074927f836982a735990e53" },
    { SDK_API, "sdk-api-src/content/winuser/nf-winuser-showwindow.md",
      "90efa5d2f7e434be4d97c1ba48592d0a2c30b5e229568eca8e13730513b138ed" },
    { SDK_API, "sdk-api-src/content/winuser/nf-winuser-updatewindow.md",
      "000ef8e2528c288e19f4562717620f16127b9137257b2b464bafd9c07c6bb752" },
    { SDK_API, "sdk-api-src/content/winuser/nf-winuser-getmessagew.md",
      "f1109b607a8f9d246aa489d0554a36b9e4ef550a55a49347cac2d19e6740fb9b" },
    { SDK_API, "sdk-api-src/content/winuser/nf-winuser-translatemessage.md",
      "8d027434f2c2332ac655f49f2722315e636ef6fbcb2de4d46f18bc8bd6519359" },
    { SDK_API, "sdk-api-src/content/winuser/nf-winuser-dispatchmessagew.md",
      "a0e994524c10abf28e226b666df59c84726d935768fd6a4e7941eef83436304f" },
    { SDK_API, "sdk-api-src/content/winuser/nf-winuser-defwindowprocw.md",
      "3e6b9144fb66a09ac11aaa9153de032eda3d94babe4f53f5502fa4d8655d23f3" },
    { SDK_API, "sdk-api-src/content/winuser/nf-winuser-postquitmessage.md",
      "1e016ee362bfafb1c5d14f6604d32d888deae61cf98d0fd3c8fad74e3692432a" },
    { SDK_API, "sdk-api-src/content/winuser/nf-winuser-destroywindow.md",
      "8476745e1ea97a8b337cdab4cedbd90447c5e6cab21c5fc419a84ee359e0ba6f" },
    { SDK_API, "sdk-api-src/content/libloaderapi/nf-libloaderapi-getmodulehandlew.md",
      "bac8e6e36b4f493a52ac413accb2cae57626f28ca1f29793d1ffac1ba6de4c5b" },
    { SDK_API, "sdk-api-src/content/winuser/nf-winuser-loadcursorw.md",
      "56841019140b16fbcc31a5f92b88c279081d029f5d05cb5f07e965256091dab8" },
    { SDK_API, "sdk-api-src/content/winuser/nf-winuser-loadiconw.md",
      "ba63eb02352b5ab3ea2ade4a8e7414ca555440dcf485fa397c9bac578946d1b7" },
    { SDK_API, "sdk-api-src/content/winuser/nf-winuser-beginpaint.md",
      "84a84d7742bfdc8a2e9dfc985c308319db53a1cbe267029350300e2c41f64dff" },
    { SDK_API, "sdk-api-src/content/winuser/nf-winuser-endpaint.md",
      "1e5117e9ce66efebcc310d8816d684c06dbb9d2e458a0aa5c0bb8f8ce31e5f3a" },
    { SDK_API, "sdk-api-src/content/winuser/nf-winuser-sendmessagew.md",
      "8664469a028ab7be2d5aa3f8d23046ee5ecc17a5aaece214703cb5c6cd64d85f" },
    { SDK_API, "sdk-api-src/content/winuser/nf-winuser-setwindowtextw.md",
      "b92a76d2e9afeff0e4f91e352708be3ab011e4388686487c38383b3966677aba" },
    { SDK_API, "sdk-api-src/content/winuser/nf-winuser-getwindowtextw.md",
      "5ed4dcbe21af7b68af695ce1e96e77c00bd357ce5581393854813f157c1e32e9" },
    { SDK_API, "sdk-api-src/content/winuser/nf-winuser-messageboxw.md",
      "de6e24e6a8b28a939518877dfbac0cf8ef7e44e3b310a30661c1cd3a3b6f26cb" },
    { SDK_API, "sdk-api-src/content/winuser/ns-winuser-wndclassexw.md",
      "d964f46a2f252e2c91b738a07a16bd36f281a5d23ebf51ce11f997eecc2a5688" },
    { SDK_API, "sdk-api-src/content/winuser/ns-winuser-msg.md",
      "5a81742b616c95c7d668e36766352d758dfd643e929ec149489c89383e77783c" },
    { SDK_API, "sdk-api-src/content/winuser/ns-winuser-paintstruct.md",
      "23d666591a8efac50fbbf088083d4ce917e4a9e984f977f00b5fa8ddf4bb0ab0" },
    { SDK_API, "sdk-api-src/content/winuser/ns-winuser-createstructw.md",
      "4de6f5bd70fab8e439f0ceb676f97009f2ac60a1c4edc16f21b6930b64f1ff32" },
    { SDK_API, "sdk-api-src/content/winuser/nc-winuser-wndproc.md",
      "accfcf1d7281acdd5dd36aa1930ccd2202bbb7ea7061d9ab0256da141b86ec87" },
    { SDK_API, "sdk-api-src/content/windef/ns-windef-point.md",
      "2cc1fbad5dde889bcedf252eb32d8c11205470ad0a1f8a3c71e116a25dd316e7" },
    { SDK_API, "sdk-api-src/content/windef/ns-windef-rect.md",
      "764b364cc057950185fd1a6bd427cade114246fe3b76a43f476bd822c3f3e68e" },
    { WIN32_DOCS, "desktop-src/winmsg/wm-create.md",
      "538520bf2f6326aae245040cea3a4947d2a8edf93b5288e4710035b65e4deeda" },
    { WIN32_DOCS, "desktop-src/menurc/wm-command.md",
      "c4d1d5f70c00d67fe011749e2de3d94f5a22bb4b354ae8f240b8c03a298993aa" },
    { WIN32_DOCS, "desktop-src/gdi/wm-paint.md",
      "d85ec83ac10a8c206ed5384b94fae01ce99704816c2a749a0bd5be2259c0955d" },
    { WIN32_DOCS, "desktop-src/winmsg/wm-destroy.md",
      "26a09a8e8b096d373bc9d9ee1b7e46015d499f79edf74244c14dfadc16c0cacb" },
    { WIN32_DOCS, "desktop-src/winmsg/wm-close.md",
      "5d3f9d0ed68d9a16903da81944eab20c00595245574301787c3ed93646e875d9" },
    { WIN32_DOCS, "desktop-src/Controls/bn-clicked.md",
      "1c1094de1bd1d98bb90859f95399f12e0d105d01445af90905199f5857f0e872" },
    { WIN32_DOCS, "desktop-src/Controls/bm-click.md",
      "560d30cd42676bf5237fccaf4cfa764f13812a870463843afde279890176cf97" },
    { WIN32_DOCS, "desktop-src/Controls/bm-getcheck.md",
      "8c911d34972a2af821cccf1d197f8e89f4fc3935ac357abfde4d8226ec9e93f9" },
    { WIN32_DOCS, "desktop-src/Controls/bm-setcheck.md",
      "2903f52e2bab29131e21d14f9f8615c39efc515518f255c91f29181aa4884407" },
    { WIN32_DOCS, "desktop-src/Controls/bm-getstate.md",
      "aace23f49e4e7e24a448048cd668616d69f3e83eb22645680044af58abab8f78" },
    { WIN32_DOCS, "desktop-src/Controls/bm-setstate.md",
      "d8915e1654f20601aab5ffe8946624912edc10948e9b97cf1cc36fbde9fba63f" },
    { WIN32_DOCS, "desktop-src/Controls/bm-setstyle.md",
      "d708affba1f147eb13078662840e0f498897b39879bc5472b3c3a18a94bde85c" },
    { WIN32_DOCS, "desktop-src/Controls/bm-getimage.md",
      "18a75e9377c9fd1ec195068aeade568ce99c7d783edb8a0c884a07e18fb1763a" },
    { WIN32_DOCS, "desktop-src/Controls/bm-setimage.md",
      "8f6ec8a4053b5bb78d4c4dc7c6be074c858b2bf8b6269e68e5a6a93b445481af" },
    { WIN32_DOCS, "desktop-src/Controls/bm-setdontclick.md",
      "ac7f7539aba14c3ca93746c01a120d95cfb219f736e70cc338314abf7345f766" },
    { WIN32_DOCS, "desktop-src/Controls/button-styles.md",
      "f0ddf2898a6c7077c3423f7bd45ca271ad9a38102009e100966e860618140a72" },
    { WIN32_DOCS, "desktop-src/winmsg/window-styles.md",
      "1cfe80782bc1aadf1a1a3a6433108926e52961e0b3ec77c4eaa913f2d3f211cc" },
};

static const DocsSourceFile MSDOS_FILES[] = {
    { MS_DOS, "v2.0/bin/SYSCALL.DOC",
      "72271dc62a60960c885da6a3d822202a80ef338d2e2f3e54570eda9dc3453da7" },
    { MS_DOS, "v2.0/bin/INT24.DOC",
      "6081a5628392d31cb1233d8fb3994883a246b01d324a4b1a159dd89ad4069e7b" },
    { MS_DOS, "v2.0/bin/DEVDRIV.DOC",
      "cd7c9e030bfe5219e1a54ff43489aeff2e3c46a895e5c6c6b5aae50d36a155d8" },
    { MS_DOS, "v2.0/bin/ANSI.DOC",
      "bc19719c34a94d451fe7afbc090e3576ba2dc64074e0e5254c07e4eed773b352" },
    { MS_DOS, "v2.0/bin/CONFIG.DOC",
      "fdd62b95e6e7d52a8756313e8d9afe752a0dbb9c36428c3576f07d8efa1ec95a" },
    { MS_DOS, "v2.0/bin/UTILITY.DOC",
      "b81f2554d24e4154013cb1c09821d2f3ad210142cea23c594c362c4c7317e1d2" },
    { MS_DOS, "v2.0/bin/INCOMP.DOC",
      "3e8b33ec4324262198bc915d15f55ec6839a34b8ed77dfaccb4097b0cac8e83f" },
    { MS_DOS, "v2.0/source/DOSSYM.ASM",
      "6ced8dec5ea565c9ae782051735550bd9fbae69b983e645425d47075aa8b1dc3" },
    { MS_DOS, "LICENSE",
      "b5179f780ec212a434efcc989a2295a140deb0bdb17182d2bf9c5f6f1f1a01c4" },
};

static const DocsSourceFile RBIL_FILES[] = {
    { RBIL, "inter61a.zip",
      "8077536135c0290ff18a4a44cf63c56339f6127f053ee673f9895837248cc947" },
    { RBIL, "inter61b.zip",
      "713e9e218eda694ed2bac8d5f02378f935f3e3132b79c92c44c14101e76b88a7" },
    { RBIL, "inter61c.zip",
      "d7a059a1700c765adb9d4bf9dbe6289621aca6ff09c0583192764ee47e2b690a" },
    { RBIL, "inter61d.zip",
      "0d0a04e84dd6a1db312157f3365fc7ee0b539af677944ace593df5236a563241" },
};

const DocsSource DOCS_SOURCES[] = {
    {
        .key = "nasm",
        .title = "NASM - The Netwide Assembler",
        .version = "3.02",
        .url = "https://www.nasm.us/pub/nasm/releasebuilds/3.02/nasm-3.02-xdoc.zip",
        .sha256 = "05c16373f980e65826dbeeadd9c83ea5c3a4007ec5f3430a30ade21975f204ae",
        .filename = "nasm-3.02-xdoc.zip",
        .license = "BSD-2-Clause",
        .license_url = "https://www.nasm.us/",
        .homepage = "https://www.nasm.us/",
        .attribution = "NASM manual, version 3.02. Copyright 1996-2025 the NASM Authors. "
                       "Distributed under the 2-clause BSD license (see section 1.1.1). Converted "
                       "to a different layout; the text is unchanged.",
    },
    {
        .key = "c",
        .title = "cppreference.com - C reference",
        .version = "20250209",
        .url = "https://github.com/PeterFeicht/cppreference-doc/releases/download/v20250209/"
               "html-book-20250209.tar.xz",
        .sha256 = "ac50671a1f52d7f0ab0911d14450eb35e8c2f812edd0e426b2cd1e3d9db91d6f",
        .filename = "html-book-20250209.tar.xz",
        .license = "CC-BY-SA 3.0 / GFDL 1.3",
        .license_url = "https://en.cppreference.com/w/Cppreference:Copyright/CC-BY-SA",
        .homepage = "https://en.cppreference.com/w/c",
        .attribution = "C reference from cppreference.com (en.cppreference.com/w/c), by the "
                       "cppreference.com contributors, dual-licensed under CC-BY-SA 3.0 and GFDL "
                       "1.3. Offline html-book 20250209 (the archive linked from "
                       "cppreference.com's Archives page). Only the C pages are used; they were "
                       "converted to a different layout (site navigation removed), the text is "
                       "unchanged. Each page links to its original on cppreference.com.",
    },
    {
        .key = "sdl",
        .title = "SDL Wiki - SDL3, SDL3_ttf, SDL3_image, SDL3_mixer",
        .version = "git 5428770",
        .url = "https://codeload.github.com/libsdl-org/sdlwiki/zip/"
               "5428770519c65a656f8c71e946596b9669171e49",
        .sha256 = "32bb36e7b628943a83e2ea600ef8eecafbf92908ecdd325381a261f82fbcf8eb",
        .filename = "sdlwiki-5428770.zip",
        .license = "CC-BY 4.0 (code examples: public domain)",
        .license_url = "https://creativecommons.org/licenses/by/4.0/",
        .homepage = "https://wiki.libsdl.org/SDL3/FrontPage",
        .attribution = "SDL Wiki (wiki.libsdl.org), by the SDL contributors, under the Creative "
                       "Commons Attribution 4.0 International license; code in the wiki examples "
                       "is in the public domain (see SDL3/FAQLicensing). Markdown from the "
                       "libsdl-org/sdlwiki repository at commit 5428770519c6, SDL3, SDL3_ttf, "
                       "SDL3_image and SDL3_mixer pages only, converted to this viewer's layout; "
                       "the text is unchanged. The \"Example\" call blocks (C call assembled from "
                       "the prototype, NASM System V call) are generated by asmdbg, not part of "
                       "the wiki.",
    },
    {
        .key = "win32",
        .title = "Win32 API - windows and buttons (Microsoft Learn)",
        .version = "sdk-api 656e965, win32 bc82a65",
        .url = "",
        .sha256 = "",
        .filename = "win32-docs",
        .license = "CC-BY 4.0 (code: MIT)",
        .license_url = "https://github.com/MicrosoftDocs/sdk-api/blob/docs/LICENSE",
        .homepage = "https://learn.microsoft.com/en-us/windows/win32/api/winuser/",
        .attribution = "Win32 reference pages from Microsoft Learn: MicrosoftDocs/sdk-api (commit "
                       "656e9656bfae) and MicrosoftDocs/win32 (commit bc82a65f74ef), (c) "
                       "Microsoft, documentation under CC-BY 4.0 and code samples under the MIT "
                       "license (LICENSE and LICENSE-CODE in each repository). Only the basic "
                       "window and button pages listed in asmdbg/docs/sources.py are used, each "
                       "file pinned by SHA256, converted to this viewer's layout; the text is "
                       "unchanged. The Syntax blocks of functions/structures, the C call of "
                       "functions without an official C sample, the NASM blocks (Win64 call, "
                       "struc, equ) and the notes are generated by asmdbg from the Windows SDK "
                       "declarations, not part of the original pages.",
        .files = WIN32_FILES,
        .file_count = sizeof WIN32_FILES / sizeof WIN32_FILES[0],
    },
    {
        .key = "msdos",
        .title = "MS-DOS 2.0 technical documentation (Microsoft)",
        .version = "2.0 (git 2d04cac)",
        .url = "",
        .sha256 = "",
        .filename = "msdos-2.0",
        .license = "MIT",
        .license_url = "https://github.com/microsoft/MS-DOS/blob/main/LICENSE",
        .homepage = "https://github.com/microsoft/MS-DOS",
        .attribution = "MS-DOS 2.0 documents (SYSCALL.DOC, INT24.DOC, DEVDRIV.DOC, ANSI.DOC, "
                       "CONFIG.DOC, UTILITY.DOC, INCOMP.DOC) and DOSSYM.ASM from the MS-DOS "
                       "source release, (c) Microsoft Corporation, under the MIT license (LICENSE "
                       "in the repository, commit 2d04cacc5322). Each document page is shown as "
                       "preformatted text, unchanged; the INT 21h function numbers on the system "
                       "call pages are taken from the EQUs in DOSSYM.ASM by asmdbg.",
        .files = MSDOS_FILES,
        .file_count = sizeof MSDOS_FILES / sizeof MSDOS_FILES[0],
    },
    {
        .key = "rbil",
        .title = "Ralf Brown's Interrupt List",
        .version = "release 61 (16jul00)",
        .url = "",
        .sha256 = "",
        .filename = "rbil-61",
        .license = "Copyright (c) 1989-2000 Ralf Brown; freely redistributable unmodified (see "
                   "INTERRUP.1ST)",
        .license_url = "https://www.cs.cmu.edu/~ralf/files.html",
        .homepage = "https://www.cs.cmu.edu/~ralf/files.html",
        .attribution = "x86/MS-DOS Interrupt List, release 61, Copyright (c) 1989-1999,2000 Ralf "
                       "Brown. The original archives inter61a-d.zip are downloaded unmodified "
                       "from the author's page and kept as they are in the documentation folder; "
                       "this viewer only shows the core entries (DOS kernel, BIOS, CPU-generated, "
                       "video BIOS and mouse driver), each with its original text. Titles, the "
                       "per-interrupt tables and the links on SeeAlso lines are generated by "
                       "asmdbg. The material is provided AS IS (see the DISCLAIMER section of "
                       "INTERRUP.1ST).",
        .files = RBIL_FILES,
        .file_count = sizeof RBIL_FILES / sizeof RBIL_FILES[0],
    },
};

const size_t DOCS_SOURCE_COUNT = sizeof DOCS_SOURCES / sizeof DOCS_SOURCES[0];

const DocsSource *docs_source_find(Str key) {
    for (size_t i = 0; i < DOCS_SOURCE_COUNT; i++) {
        if (str_equal(str_from_cstr(DOCS_SOURCES[i].key), key)) {
            return &DOCS_SOURCES[i];
        }
    }
    return nullptr;
}
