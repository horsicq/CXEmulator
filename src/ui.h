/* Copyright (c) 2026 hors<horsicq@gmail.com>. SPDX-License-Identifier: MIT */
#ifndef CXEMULATOR_UI_H
#define CXEMULATOR_UI_H

#include <xxwidgets/xxwidgets.h>

int cxemulator_ui_run(int argc, char **argv, xxwidgets_backend backend);
#ifdef _WIN32
int cxemulator_ui_windows_arguments(int *argc, char ***argv);
void cxemulator_ui_free_arguments(int argc, char **argv);
#endif

#endif
