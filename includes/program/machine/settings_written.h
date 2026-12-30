// base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
// SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
// settings_written.h: the read of one key over the layers of settings (settings_written.c). The records of the call are
// in settings.h
#ifndef SETTINGS_WRITTEN_H
#define SETTINGS_WRITTEN_H
#include "program/machine/settings.h"
#include "embed_dispatch_layout.h"

// the text of `key` that the layers set over the reader's own, or under it, EMBED_NULL where they set none
// (settings_written.c)
const char *settings_layer(const SettingsKeyCfg *args);

typedef struct
{
    const char *(*layer)(const SettingsKeyCfg *args);
} SettingsLayerNs;
EMBED_TABLE_LAYOUT(SettingsLayerNs, layer);
EMBED_TABLE_STORAGE SettingsLayerNs settings_layered EMBED_UNUSED = {
    .layer = settings_layer,
};

#endif
