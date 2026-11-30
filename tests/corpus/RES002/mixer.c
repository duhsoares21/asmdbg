typedef struct MIX_Mixer MIX_Mixer;
typedef struct MIX_Track MIX_Track;
typedef unsigned int SDL_AudioDeviceID;
typedef struct SDL_AudioSpec SDL_AudioSpec;
MIX_Mixer *MIX_CreateMixerDevice(SDL_AudioDeviceID devid, const SDL_AudioSpec *spec);
MIX_Track *MIX_CreateTrack(MIX_Mixer *mixer);
void MIX_Quit(void);
