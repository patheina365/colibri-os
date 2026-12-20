/* Firefox -- the app in the app list that starts Firefox.

   Firefox itself is a runtime (runtimes/firefox): Mozilla's real Firefox for Linux, unchanged, on Colibri's Linux
   layer, with GTK, X11 and Sound as the runtimes it needs. This app is only its entry in the app list: it starts
   the runtime's "firefox" (with the file or web address it was opened with) and ends. Firefox's windows are
   windows of the Wayland app (apps/wayland). The icon is Firefox's own (tools/prepare_firefox.py copies it here). */
#include <colibri.h>

#define FIREFOX "/system/runtimes/firefox/bin/firefox"

int main(int argc, char **argv) {
    if (c_spawn_with(FIREFOX, argc > 1 ? argv[1] : 0) < 0)
        c_notify("Firefox is not installed yet: install the Firefox runtime first.");
    return 0;
}
