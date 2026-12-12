/* Probe: does SDL2 (sdl2-compat) open an audio device with the dummy and
   disk drivers, and does the disk driver write exactly the queued PCM? */
#include <SDL.h>
#include <stdio.h>
#include <string.h>
int main(void) {
  if (SDL_Init(SDL_INIT_AUDIO) != 0) { printf("init failed: %s\n", SDL_GetError()); return 1; }
  printf("driver: %s\n", SDL_GetCurrentAudioDriver());
  SDL_AudioSpec want, have;
  SDL_zero(want);
  want.freq = 16000; want.format = AUDIO_S16LSB; want.channels = 2; want.samples = 256;
  SDL_AudioDeviceID dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
  if (!dev) { printf("open failed: %s\n", SDL_GetError()); return 1; }
  printf("have: freq %d channels %d samples %d format 0x%x\n", have.freq, have.channels, have.samples, have.format);
  static Sint16 pcm[2 * 1600];
  for (int i = 0; i < 1600; ++i) { Sint16 v = (Sint16)(((i / 20) & 1) ? 4000 : -4000); pcm[2*i] = v; pcm[2*i+1] = (Sint16)(v / 2); }
  SDL_QueueAudio(dev, pcm, sizeof pcm);
  printf("queued %u bytes\n", SDL_GetQueuedAudioSize(dev));
  SDL_PauseAudioDevice(dev, 0);
  Uint32 t0 = SDL_GetTicks();
  while (SDL_GetQueuedAudioSize(dev) > 0 && SDL_GetTicks() - t0 < 3000) SDL_Delay(5);
  printf("drained after %u ms, left %u\n", SDL_GetTicks() - t0, SDL_GetQueuedAudioSize(dev));
  SDL_Delay(100);
  SDL_CloseAudioDevice(dev);
  SDL_Quit();
  return 0;
}
