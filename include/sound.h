#pragma once
void SoundDesktop(int active);
void SoundPoll(void);
int SoundBusy(void);
typedef void (*SoundLog)(const char *);
int SoundCommand(const char *line, SoundLog log);
const char *SoundPlay(const char *path);
