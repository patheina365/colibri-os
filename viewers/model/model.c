/* Viewer for 3D models (STL, OBJ, PLY, glTF, 3MF): turn it with the mouse, move it with Shift
   (or the right button), zoom with the wheel; a double click shows all of it again.
   For looking only: nothing is changed. The file reader reads it (c_read_model), the SDK draws it (c_model_draw). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <colibri.h>

static CModel *model;
static CModelView view, fitted;
static int W, H;
static int moving;                      /* while the mouse moves it: quick pictures; when still: smooth ones */
static int fine_later;                  /* the smooth picture is still to come */
static int drag, drag_x, drag_y, shift;

static void tilt_in(void) { if (view.tilt > 1.55f) view.tilt = 1.55f; if (view.tilt < -1.55f) view.tilt = -1.55f; }

static void zoom_by(float f) {
    view.distance /= f;
    if (view.distance < fitted.distance * 0.02f) view.distance = fitted.distance * 0.02f;
    if (view.distance > fitted.distance * 20) view.distance = fitted.distance * 20;
}

static int open_(const char *path, int w, int h, CViewInfo *info) {
    CModelInfo i;
    char size[32], why[200];
    const CFileType *t = c_file_type(path);
    int k = 0;
    W = w; H = h;
    {   /* the file reader reads it, with the files it names in the folders below (glTF pictures, OBJ materials) */
        CRead *r = c_read_open(path, C_READ_FOLDERS);
        model = c_read_model(r, why, sizeof(why));
        c_read_close(r);
    }
    if (!model) { snprintf(info->why, sizeof(info->why), "%s", why); return -1; }
    c_model_info(model, &i);
    c_model_view_fit(model, &fitted);
    view = fitted;
    snprintf(info->kind, sizeof(info->kind), "%s, %d triangle%s", t ? t->name : "3D model", i.triangles, i.triangles == 1 ? "" : "s");
    k += snprintf(info->facts + k, sizeof(info->facts) - (size_t)k, "Format\t%s\nTriangles\t%d\nPoints\t%d\n", i.format, i.triangles, i.points);
    if (i.parts > 1 && k < (int)sizeof(info->facts)) k += snprintf(info->facts + k, sizeof(info->facts) - (size_t)k, "Parts\t%d\n", i.parts);
    if (i.pictures && k < (int)sizeof(info->facts)) k += snprintf(info->facts + k, sizeof(info->facts) - (size_t)k, "Pictures on it\t%d\n", i.pictures);
    snprintf(size, sizeof(size), "%s%s", i.units[0] ? " " : "", i.units);
    if (k < (int)sizeof(info->facts))                       /* up is y inside: width x, depth z, height y */
        k += snprintf(info->facts + k, sizeof(info->facts) - (size_t)k, "Size (w x d x h)\t%.4g x %.4g x %.4g%s\n", i.size[0], i.size[2], i.size[1], size);
    if (i.note[0]) snprintf(info->why, sizeof(info->why), "%s", i.note);
    return 0;
}

static void draw(CWindow *c, CUi *ui) {
    (void)ui;
    W = c->w; H = c->h;
    for (int y = 0; y < H; y++) {                           /* a soft light from above */
        float t = (float)y / (H > 1 ? H - 1 : 1);
        CColor top = c_theme.dark ? C_RGB(44, 47, 56) : C_RGB(246, 247, 250), bottom = c_theme.dark ? C_RGB(22, 24, 30) : C_RGB(214, 218, 226);
        int r = (int)((top >> 16 & 255) * (1 - t) + (bottom >> 16 & 255) * t), g = (int)((top >> 8 & 255) * (1 - t) + (bottom >> 8 & 255) * t), b = (int)((top & 255) * (1 - t) + (bottom & 255) * t);
        c_fill(c, 0, y, W, 1, C_RGB(r, g, b));
    }
    c_model_draw(model, &view, c, 0, 0, W, H, !moving);
    if (moving) fine_later = 1; else fine_later = 0;
}

static int event(const CEvent *e, CUi *ui) {
    static uint64_t last;
    (void)ui;
    switch (e->type) {
    case EV_WHEEL: zoom_by(e->wheel > 0 ? 1.15f : 1 / 1.15f); moving = 1; return 1;
    case EV_MOUSE_DOWN:
        if (c_millis() - last < C_DOUBLE_CLICK) { view = fitted; last = 0; moving = 0; return 1; }
        last = c_millis();
        drag = 1; drag_x = e->x; drag_y = e->y; shift = (e->mods & (MOD_SHIFT | MOD_CTRL)) != 0;
        return 0;
    case EV_MOUSE_MOVE: {
        float dx = (float)(e->x - drag_x), dy = (float)(e->y - drag_y);
        if (!drag && !(e->buttons & 2)) return 0;
        if (!drag) { drag = 1; drag_x = e->x; drag_y = e->y; shift = 1; return 0; }      /* the right button: moving */
        drag_x = e->x; drag_y = e->y;
        if (shift || (e->buttons & 2)) {                    /* the model goes along with the mouse */
            float per = view.distance * 0.6f * 2 / (W < H ? W : H);     /* (0.6: the angle of view, model.c FOV) */
            view.x -= dx * per;
            view.y += dy * per;
        } else {
            view.turn += dx * 0.01f;
            view.tilt += dy * 0.01f;
            tilt_in();
        }
        moving = 1;
        return 1;
    }
    case EV_MOUSE_UP:
        drag = 0;
        if (moving) { moving = 0; return 1; }               /* the smooth picture now */
        return 0;
    case EV_KEY:
        switch (e->key) {
        case K_LEFT: view.turn -= 0.2f; break;
        case K_RIGHT: view.turn += 0.2f; break;
        case K_UP: view.tilt -= 0.2f; tilt_in(); break;
        case K_DOWN: view.tilt += 0.2f; tilt_in(); break;
        default: return 0;
        }
        moving = 0;
        return 1;
    }
    return 0;
}

static int command(int what, int number, const char *text) {
    (void)number; (void)text;
    moving = 0;
    switch (what) {
    case C_VIEW_ZOOM_IN: zoom_by(1.25f); return 1;
    case C_VIEW_ZOOM_OUT: zoom_by(1 / 1.25f); return 1;
    case C_VIEW_ZOOM_FIT: case C_VIEW_ZOOM_REAL: view = fitted; return 1;
    case C_VIEW_TURN: view.turn += 3.14159265f / 2; return 1;
    }
    return 0;
}

static void info(CViewInfo *i) {
    i->zoom = (int)(fitted.distance / view.distance * 100 + 0.5f);
    i->can = C_VIEW_CAN_ZOOM | C_VIEW_CAN_TURN | C_VIEW_CAN_ARROWS;
}

static int work(void) {                 /* the wheel stopped: the smooth picture */
    if (fine_later && !drag) { moving = 0; fine_later = 0; c_viewer_redraw(); }
    return 0;
}

int main(int argc, char **argv) {
    static const CViewer v = {C_VIEW_CAN_ZOOM | C_VIEW_CAN_TURN | C_VIEW_CAN_ARROWS, open_, draw, event, command, info, work};
    return c_viewer_main(&v, argc, argv);
}
