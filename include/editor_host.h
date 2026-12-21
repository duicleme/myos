#pragma once
typedef void (*EditorLog)(const char *);
int PrepareEditorElf(const char *path, EditorLog log);
void InstallEditorElf(EditorLog log);
void EndEditorElf(void);
int IsEditorElf(void);
int EditorInvoke(unsigned op, int a, int b);
