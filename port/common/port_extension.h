#pragma once
/*
 * Optional lifecycle callbacks for build extensions (PORT_EXTENSIONS).
 */
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct PortExtensionCallbacks {
    void (*prepare)(const char* elf);
    void (*start)(const char* elf);
    void (*frame_poll)(void);
    void (*stop)(void);
} PortExtensionCallbacks;

int port_extension_register(const PortExtensionCallbacks* callbacks);
const PortExtensionCallbacks* port_extension(void);

#ifdef __cplusplus
}
#endif
