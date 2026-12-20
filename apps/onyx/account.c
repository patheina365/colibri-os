/* Onyx -- accounts.

   Microsoft: the official way for devices without a keyboard to sign in (the OAuth "device code").
   Onyx shows a short code; the person opens microsoft.com/link on any device, types it and signs in
   THERE. Onyx never sees a password -- it only gets tokens back, then asks Xbox Live and Minecraft's
   own service for the game account (name, UUID, a token for the game).
   This needs an app registered at Microsoft (its "client ID", set in Settings) that Mojang allowed
   to use Minecraft's service.

   Offline: a name only, for playing alone and for testing (no Microsoft service is asked).

   Saved in /documents/Onyx/accounts.json: names and tokens, never a password. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "onyx.h"

#define MS "https://login.microsoftonline.com/consumers/oauth2/v2.0/"
#define XBL "https://user.auth.xboxlive.com/user/authenticate"
#define XSTS "https://xsts.auth.xboxlive.com/xsts/authorize"
#define MC_LOGIN "https://api.minecraftservices.com/authentication/login_with_xbox"
#define MC_PROFILE "https://api.minecraftservices.com/minecraft/profile"
#define ACCOUNTS ONYX_DIR "/accounts.json"

Account accounts[MAX_ACCOUNTS];
int account_count, account_chosen;

/* --- The file ------------------------------------------------------------------------------- */
void accounts_load(void) {
    size_t n;
    char why[100], *text = c_file_load(ACCOUNTS, 1 << 20, &n, 0);
    CJson *root;
    account_count = 0;
    if (!text) return;
    root = c_json_parse(text, n, why, sizeof(why));
    free(text);
    for (int i = 0; root && i < c_json_count(c_json_get(root, "accounts")) && account_count < MAX_ACCOUNTS; i++) {
        const CJson *a = c_json_at(c_json_get(root, "accounts"), i);
        Account *o = &accounts[account_count];
        memset(o, 0, sizeof(*o));
        o->microsoft = (int)c_json_num(c_json_get(a, "microsoft"), 0);
        snprintf(o->name, sizeof(o->name), "%s", c_json_text(c_json_get(a, "name")));
        snprintf(o->uuid, sizeof(o->uuid), "%s", c_json_text(c_json_get(a, "uuid")));
        snprintf(o->token, sizeof(o->token), "%s", c_json_text(c_json_get(a, "token")));
        snprintf(o->refresh, sizeof(o->refresh), "%s", c_json_text(c_json_get(a, "refresh")));
        o->expires = (long long)c_json_num(c_json_get(a, "expires"), 0);
        if (o->name[0]) account_count++;
    }
    account_chosen = (int)c_json_num(c_json_get(root, "chosen"), 0);
    if (account_chosen >= account_count) account_chosen = 0;
    c_json_free(root);
}

void accounts_save(void) {
    CBuf b = {0};
    char num[80];
    snprintf(num, sizeof(num), "{\n  \"chosen\": %d,\n  \"accounts\": [", account_chosen);
    c_buf_adds(&b, num);
    for (int i = 0; i < account_count; i++) {
        Account *a = &accounts[i];
        snprintf(num, sizeof(num), "%s\n    {\"microsoft\": %d, \"name\": ", i ? "," : "", a->microsoft);
        c_buf_adds(&b, num);
        c_json_add_text(&b, a->name);
        c_buf_adds(&b, ", \"uuid\": ");
        c_json_add_text(&b, a->uuid);
        c_buf_adds(&b, ", \"token\": ");
        c_json_add_text(&b, a->token);
        c_buf_adds(&b, ", \"refresh\": ");
        c_json_add_text(&b, a->refresh);
        snprintf(num, sizeof(num), ", \"expires\": %lld}", a->expires);
        c_buf_adds(&b, num);
    }
    c_buf_adds(&b, "\n  ]\n}\n");
    c_save_file(ACCOUNTS, b.data, b.len);
    c_buf_free(&b);
}

/* the UUID the game gives a name without an account: version 3 of "OfflinePlayer:<name>" */
static void offline_uuid(const char *name, char *out, int max) {
    char text[64];
    unsigned char h[16];
    snprintf(text, sizeof(text), "OfflinePlayer:%s", name);
    c_md5(text, strlen(text), h);
    h[6] = (h[6] & 0x0F) | 0x30;
    h[8] = (h[8] & 0x3F) | 0x80;
    snprintf(out, max, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             h[0], h[1], h[2], h[3], h[4], h[5], h[6], h[7], h[8], h[9], h[10], h[11], h[12], h[13], h[14], h[15]);
}

int account_add_offline(const char *name) {
    Account *a;
    int n = 0;
    for (const char *s = name; *s; s++, n++)                /* the game's rule: 3-16 of a-z A-Z 0-9 _ */
        if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') || *s == '_')) return -1;
    if (n < 3 || n > 16 || account_count >= MAX_ACCOUNTS) return -1;
    a = &accounts[account_count];
    memset(a, 0, sizeof(*a));
    snprintf(a->name, sizeof(a->name), "%s", name);
    offline_uuid(name, a->uuid, sizeof(a->uuid));
    snprintf(a->token, sizeof(a->token), "0");
    account_chosen = account_count++;
    accounts_save();
    return 0;
}

void account_remove(int i) {
    if (i < 0 || i >= account_count) return;
    memset(&accounts[i], 0, sizeof(Account));             /* (the tokens do not stay in memory) */
    memmove(&accounts[i], &accounts[i + 1], (account_count - i - 1) * sizeof(Account));
    account_count--;
    if (account_chosen >= account_count) account_chosen = account_count ? account_count - 1 : 0;
    accounts_save();
}

/* --- Microsoft ------------------------------------------------------------------------------ */
static int client_id(char *out, int max) { return c_pref_text("client_id", out, max) == 0 && out[0]; }
int ms_client_ready(void) { char id[100]; return client_id(id, sizeof(id)); }

/* "a=1&b=2" with each value escaped */
static void form_add(CBuf *b, const char *name, const char *value) {
    if (b->len) c_buf_addc(b, '&');
    c_buf_adds(b, name);
    c_buf_addc(b, '=');
    c_url_encode_component(value, b);
}

static CJson *post_form(const char *url, const char *form, int *status, char *err, int max) {
    size_t n;
    char why[100], *text = post_now(url, form, "application/x-www-form-urlencoded", "Accept: application/json\r\n", status, &n, err, max);
    CJson *root;
    if (!text) return 0;
    root = c_json_parse(text, n, why, sizeof(why));
    free(text);
    if (!root) snprintf(err, max, c_tr("The answer of %s is broken"), "Microsoft");
    return root;
}

static CJson *post_json(const char *url, const char *json, const char *headers, int *status, char *err, int max) {
    size_t n;
    char why[100], *text = post_now(url, json, "application/json", headers, status, &n, err, max);
    CJson *root;
    if (!text) return 0;
    root = c_json_parse(text, n, why, sizeof(why));
    free(text);
    if (!root && *status == 200) snprintf(err, max, "%s", c_tr("A sign-in service gave a broken answer"));
    return root;
}

int ms_start(DeviceCode *dc, char *err, int max) {
    char id[100];
    CBuf form = {0};
    int status = 0;
    CJson *r;
    memset(dc, 0, sizeof(*dc));
    if (!client_id(id, sizeof(id))) { snprintf(err, max, "%s", c_tr("Onyx needs an app ID from Microsoft first (Settings)")); return -1; }
    form_add(&form, "client_id", id);
    form_add(&form, "scope", "XboxLive.signin offline_access");
    r = post_form(MS "devicecode", form.data, &status, err, max);
    c_buf_free(&form);
    if (!r) return -1;
    snprintf(dc->user_code, sizeof(dc->user_code), "%s", c_json_text(c_json_get(r, "user_code")));
    snprintf(dc->device_code, sizeof(dc->device_code), "%s", c_json_text(c_json_get(r, "device_code")));
    snprintf(dc->verify_url, sizeof(dc->verify_url), "%s", c_json_text(c_json_get(r, "verification_uri")));
    dc->interval = (int)c_json_num(c_json_get(r, "interval"), 5);
    dc->expires_in = (int)c_json_num(c_json_get(r, "expires_in"), 900);
    dc->started = now_seconds();
    if (!dc->user_code[0]) {
        const char *e = c_json_text(c_json_get(r, "error_description"));
        snprintf(err, max, c_tr("Microsoft said no: %.150s"), e[0] ? e : c_json_text(c_json_get(r, "error")));
    }
    c_json_free(r);
    return dc->user_code[0] ? 0 : -1;
}

/* Microsoft's token -> Xbox Live -> XSTS -> Minecraft's token and profile, into a */
static int to_minecraft(Account *a, const char *ms_token, char *err, int max) {
    CBuf body = {0};
    char uhs[64], xbl[4096], headers[2400];
    int status = 0;
    CJson *r;
    /* Xbox Live */
    c_buf_adds(&body, "{\"Properties\": {\"AuthMethod\": \"RPS\", \"SiteName\": \"user.auth.xboxlive.com\", \"RpsTicket\": ");
    { char t[2300]; snprintf(t, sizeof(t), "d=%s", ms_token); c_json_add_text(&body, t); }
    c_buf_adds(&body, "}, \"RelyingParty\": \"http://auth.xboxlive.com\", \"TokenType\": \"JWT\"}");
    r = post_json(XBL, body.data, "Accept: application/json\r\n", &status, err, max);
    c_buf_free(&body);
    if (!r || status != 200) { if (!err[0]) snprintf(err, max, c_tr("Xbox Live said %d"), status); c_json_free(r); return -1; }
    snprintf(xbl, sizeof(xbl), "%s", c_json_text(c_json_get(r, "Token")));
    snprintf(uhs, sizeof(uhs), "%s", c_json_text(c_json_path(r, "DisplayClaims.xui.0.uhs")));
    c_json_free(r);
    /* XSTS: the token for Minecraft's service */
    c_buf_adds(&body, "{\"Properties\": {\"SandboxId\": \"RETAIL\", \"UserTokens\": [");
    c_json_add_text(&body, xbl);
    c_buf_adds(&body, "]}, \"RelyingParty\": \"rp://api.minecraftservices.com/\", \"TokenType\": \"JWT\"}");
    r = post_json(XSTS, body.data, "Accept: application/json\r\n", &status, err, max);
    c_buf_free(&body);
    if (!r || status != 200) {
        double x = c_json_num(c_json_get(r, "XErr"), 0);
        if (x == 2148916233.0) snprintf(err, max, "%s", c_tr("This Microsoft account has no Xbox profile yet: sign in once at xbox.com"));
        else if (x == 2148916238.0) snprintf(err, max, "%s", c_tr("This is a child's account: an adult must add it to a Microsoft family first"));
        else if (!err[0]) snprintf(err, max, c_tr("Xbox Live said %d"), status);
        c_json_free(r);
        return -1;
    }
    /* Minecraft's own token */
    c_buf_adds(&body, "{\"identityToken\": ");
    { char t[4300]; snprintf(t, sizeof(t), "XBL3.0 x=%s;%s", uhs, c_json_text(c_json_get(r, "Token"))); c_json_add_text(&body, t); }
    c_buf_adds(&body, "}");
    c_json_free(r);
    r = post_json(MC_LOGIN, body.data, "Accept: application/json\r\n", &status, err, max);
    c_buf_free(&body);
    if (!r || status != 200) {
        if (status == 403) snprintf(err, max, "%s", c_tr("Minecraft's service does not allow this app ID yet (Mojang has to allow it)"));
        else if (!err[0]) snprintf(err, max, c_tr("Minecraft's service said %d"), status);
        c_json_free(r);
        return -1;
    }
    snprintf(a->token, sizeof(a->token), "%s", c_json_text(c_json_get(r, "access_token")));
    a->expires = now_seconds() + (long long)c_json_num(c_json_get(r, "expires_in"), 86400) - 60;
    c_json_free(r);
    /* the profile: name and UUID (404 = this account does not own the game) */
    {
        CFetch *f;
        snprintf(headers, sizeof(headers), "Authorization: Bearer %s\r\nAccept: application/json\r\n", a->token);
        f = c_fetch_request("GET", MC_PROFILE, headers, 0, 0, 0);
        while (f && !c_fetch_pump(f)) { if (while_waiting) while_waiting(); else usleep(2000); }
        if (!f || !c_fetch_ok(f) || c_fetch_status(f) != 200) {
            int st = f ? c_fetch_status(f) : 0;
            snprintf(err, max, "%s", st == 404 ? c_tr("This account does not own Minecraft: Java Edition")
                                               : c_tr("Minecraft's service gave no profile"));
            c_fetch_free(f);
            return -1;
        }
        {
            size_t n;
            char why[100], *text = c_fetch_body(f, &n);
            CJson *p = c_json_parse(text, n, why, sizeof(why));
            snprintf(a->name, sizeof(a->name), "%s", c_json_text(c_json_get(p, "name")));
            snprintf(a->uuid, sizeof(a->uuid), "%s", c_json_text(c_json_get(p, "id")));
            c_json_free(p);
        }
        c_fetch_free(f);
    }
    a->microsoft = 1;
    return a->name[0] ? 0 : -1;
}

int ms_poll(DeviceCode *dc, char *err, int max) {
    char id[100];
    CBuf form = {0};
    int status = 0, r;
    CJson *t;
    Account a;
    const char *e;
    if (now_seconds() - dc->started > dc->expires_in) { snprintf(err, max, "%s", c_tr("The code ran out: start again")); return -1; }
    if (!client_id(id, sizeof(id))) return -1;
    form_add(&form, "grant_type", "urn:ietf:params:oauth:grant-type:device_code");
    form_add(&form, "client_id", id);
    form_add(&form, "device_code", dc->device_code);
    t = post_form(MS "token", form.data, &status, err, max);
    c_buf_free(&form);
    if (!t) return -1;
    e = c_json_text(c_json_get(t, "error"));
    if (!strcmp(e, "authorization_pending")) { c_json_free(t); err[0] = 0; return 0; }
    if (!strcmp(e, "slow_down")) { dc->interval += 5; c_json_free(t); err[0] = 0; return 0; }
    if (e[0]) {
        snprintf(err, max, "%s", !strcmp(e, "authorization_declined") ? c_tr("The sign-in was declined")
                               : !strcmp(e, "expired_token") ? c_tr("The code ran out: start again") : c_tr("Microsoft said no"));
        c_json_free(t);
        return -1;
    }
    memset(&a, 0, sizeof(a));
    snprintf(a.refresh, sizeof(a.refresh), "%s", c_json_text(c_json_get(t, "refresh_token")));
    r = to_minecraft(&a, c_json_text(c_json_get(t, "access_token")), err, max);
    c_json_free(t);
    if (r < 0) return -1;
    for (int i = 0; i < account_count; i++)                 /* signed in again: replace the old entry */
        if (accounts[i].microsoft && !strcmp(accounts[i].uuid, a.uuid)) { accounts[i] = a; account_chosen = i; accounts_save(); return 1; }
    if (account_count >= MAX_ACCOUNTS) { snprintf(err, max, "%s", c_tr("There are too many accounts")); return -1; }
    accounts[account_count] = a;
    account_chosen = account_count++;
    accounts_save();
    memset(&a, 0, sizeof(a));
    return 1;
}

int ms_refresh(Account *a, char *err, int max) {
    char id[100];
    CBuf form = {0};
    int status = 0, r;
    CJson *t;
    if (!a->microsoft || now_seconds() < a->expires) return 0;   /* still good */
    if (!client_id(id, sizeof(id)) || !a->refresh[0]) { snprintf(err, max, "%s", c_tr("Please sign in again")); return -1; }
    form_add(&form, "grant_type", "refresh_token");
    form_add(&form, "client_id", id);
    form_add(&form, "scope", "XboxLive.signin offline_access");
    form_add(&form, "refresh_token", a->refresh);
    t = post_form(MS "token", form.data, &status, err, max);
    c_buf_free(&form);
    if (!t) return -1;
    if (!c_json_text(c_json_get(t, "access_token"))[0]) { snprintf(err, max, "%s", c_tr("Please sign in again")); c_json_free(t); return -1; }
    if (c_json_text(c_json_get(t, "refresh_token"))[0]) snprintf(a->refresh, sizeof(a->refresh), "%s", c_json_text(c_json_get(t, "refresh_token")));
    r = to_minecraft(a, c_json_text(c_json_get(t, "access_token")), err, max);
    c_json_free(t);
    if (r == 0) accounts_save();
    return r;
}
