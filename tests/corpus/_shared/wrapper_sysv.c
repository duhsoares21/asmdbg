/*
 * Prototipos minimos para o corpus do asmdbg.
 * Assinaturas de um wrapper SysV real (wrapper/wrapper_sysv.c de um projeto SDL3),
 * sem depender dos headers do SDL: os tipos do SDL viram structs opacas.
 * Definicoes com corpo = simbolos fornecidos pelo projeto C (resolvem extern).
 * Declaracoes sem corpo = simbolos fornecidos por bibliotecas.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#if defined(_WIN32)
#define SYSV __attribute__((sysv_abi))
#else
#define SYSV
#endif

typedef struct SDL_Window SDL_Window;
typedef struct SDL_Renderer SDL_Renderer;
typedef struct TTF_Font TTF_Font;
typedef struct TTF_Text TTF_Text;
typedef struct TTF_TextEngine TTF_TextEngine;
typedef struct MIX_Track MIX_Track;
typedef uint8_t Uint8;
typedef uint32_t SDL_PropertiesID;
typedef uint64_t SDL_WindowFlags;

/* Bibliotecas (Win64 nativo no Windows) */
extern void SDL_Log(const char *fmt, ...);

/* Wrappers System V do projeto */
SYSV bool SDL_CreateWindowAndRenderer_sysv(const char *title, int width, int height,
                                           SDL_WindowFlags window_flags,
                                           SDL_Window **window, SDL_Renderer **renderer)
{ (void)title; (void)width; (void)height; (void)window_flags; (void)window; (void)renderer; return false; }

SYSV bool SDL_RenderPresent_sysv(SDL_Renderer *renderer)
{ (void)renderer; return false; }

SYSV bool MIX_PlayTrack_sysv(MIX_Track *track, SDL_PropertiesID options)
{ (void)track; (void)options; return false; }

SYSV TTF_Font* TTF_OpenFont_sysv(const char *fontname, float ptsize)
{ (void)fontname; (void)ptsize; return NULL; }

SYSV void TTF_CloseFont_sysv(TTF_Font *font)
{ (void)font; }

SYSV void TTF_Quit_sysv(void)
{ }

SYSV TTF_TextEngine* TTF_CreateRendererTextEngine_sysv(SDL_Renderer **renderer)
{ (void)renderer; return NULL; }

SYSV TTF_Text* TTF_CreateText_sysv(TTF_TextEngine *engine, TTF_Font *font, const char *text, size_t length)
{ (void)engine; (void)font; (void)text; (void)length; return NULL; }

SYSV bool TTF_SetTextColor_sysv(TTF_Text *text, Uint8 r, Uint8 g, Uint8 b, Uint8 a)
{ (void)text; (void)r; (void)g; (void)b; (void)a; return false; }

SYSV bool TTF_SetTextString_sysv(TTF_Text *text, const char *string, size_t length)
{ (void)text; (void)string; (void)length; return false; }

SYSV bool TTF_DrawRendererText_sysv(TTF_Text *text, float x, float y)
{ (void)text; (void)x; (void)y; return false; }

SYSV void IntToString(int32_t value, char *buffer)
{
    sprintf(buffer, "%d", value);
}
