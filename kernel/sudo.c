/* Colibri OS -- sudo: some things need the password.

   Switching off and the crash test only work for a program that has given
   the right password in the last 5 minutes. The password is never stored,
   only a fingerprint of it (SHA-256 with a random "salt"); every user has
   one (users.c, /system/users.key). Only users with the sudo right count. */
#include "kernel.h"

/* --- SHA-256 ------------------------------------------------------------------ */
static const u32 K256[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};
#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha256_block(u32 *h, const u8 *b) {
    u32 w[64], a, bb, c, d, e, f, g, hh, i;
    for (i = 0; i < 16; i++) w[i] = (u32)b[4 * i] << 24 | (u32)b[4 * i + 1] << 16 | (u32)b[4 * i + 2] << 8 | b[4 * i + 3];
    for (i = 16; i < 64; i++) {
        u32 s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        u32 s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = h[0]; bb = h[1]; c = h[2]; d = h[3]; e = h[4]; f = h[5]; g = h[6]; hh = h[7];
    for (i = 0; i < 64; i++) {
        u32 t1 = hh + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K256[i] + w[i];
        u32 t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & bb) ^ (a & c) ^ (bb & c));
        hh = g; g = f; f = e; e = d + t1; d = c; c = bb; bb = a; a = t1 + t2;
    }
    h[0] += a; h[1] += bb; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

void sha256(const u8 *data, u64 n, u8 out[32]) {
    u32 h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    u8 last[128];
    u64 i, rest;
    for (i = 0; i + 64 <= n; i += 64) sha256_block(h, data + i);
    rest = n - i;
    memset(last, 0, sizeof(last));
    memcpy(last, data + i, rest);
    last[rest] = 0x80;
    {
        u64 total = rest + 1 + 8 <= 64 ? 64 : 128, bits = n * 8;
        for (int k = 0; k < 8; k++) last[total - 1 - k] = (u8)(bits >> (8 * k));
        sha256_block(h, last);
        if (total == 128) sha256_block(h, last + 64);
    }
    for (i = 0; i < 8; i++) { out[4 * i] = h[i] >> 24; out[4 * i + 1] = h[i] >> 16; out[4 * i + 2] = h[i] >> 8; out[4 * i + 3] = h[i]; }
}

/* --- The password ---------------------------------------------------------------- */
static u64 last_wrong;

/* fingerprint = SHA-256 repeated 5000 times over salt + password (slow to guess) */
void pw_fingerprint(const u8 salt[16], const char *pw, u8 out[32]) {
    u8 buf[16 + 128 + 32];
    u64 n = strlen(pw);
    if (n > 128) n = 128;
    memcpy(buf, salt, 16);
    memcpy(buf + 16, pw, n);
    sha256(buf, 16 + n, out);
    for (int i = 0; i < 5000; i++) {
        memcpy(buf, out, 32);
        memcpy(buf + 32, salt, 16);
        sha256(buf, 48, out);
    }
}

/* Is sudo guarded for whoever works now? With no password anywhere there is nothing to protect (one person,
   no password) -- but a user WITHOUT the sudo right never gets it that way: for them it is always guarded,
   only the password of a user who may (an administrator typing theirs) opens it. Every "only with sudo"
   check in the kernel goes through this one place. */
int sudo_has_password(void) {
    if (users_count() && users_current() >= 0 && !(users_rights(users_current()) & C_RIGHT_SUDO)) return 1;
    return users_sudo_protected();
}
static void set_password(const char *pw) { users_set_own_password(pw); }
static int check_password(const char *pw) { return users_sudo_password(pw); }

/* --- Too many wrong passwords -------------------------------------------------
   Every wrong password counts, wherever it was typed (lock screen, sudo,
   emergency console), and the count survives a restart (it is a setting):
     1-2 wrong: try again at once
     3rd: wait 1 minute, 4th: 5, 5th: 10, 6th: 20, 7th: 60, 8th: 2 hours, 9th: 4 hours
     10th: the PC is locked. Only the emergency console (F8 while starting,
     or F8 held 5 s) still takes the password -- 3 more tries. After those,
     only a reset of the PC is left (everything of yours is wiped).
   The right password sets everything back to 0. */
#define LOCK_AFTER 10
#define RESCUE_TRIES 3
static const int wait_minutes[LOCK_AFTER] = {0, 0, 1, 5, 10, 20, 60, 120, 240, 0};

static i64 wall_seconds(void) {                     /* survives a restart, unlike ticks */
    Time t;
    rtc_read(&t);
    return time_seconds(&t);
}
int sudo_fails(void) { return (int)prefs_get_int("system.pw_fails", 0); }
int sudo_locked_out(void) { return sudo_fails() >= LOCK_AFTER; }
int sudo_rescue_tries_left(void) {
    int left = RESCUE_TRIES - (int)prefs_get_int("system.pw_rescue_fails", 0);
    return left > 0 ? left : 0;
}
/* seconds still to wait before the next try (0 = go) */
i64 sudo_wait_seconds(void) {
    i64 until = prefs_get_int("system.pw_wait_until", 0), now = wall_seconds();
    if (until > now + 5 * 3600) until = now + 5 * 3600;          /* the clock jumped back: never more than the longest wait */
    return until > now ? until - now : 0;
}
static void counted_wrong(int rescue) {
    int fails = sudo_fails() + (rescue ? 0 : 1);
    last_wrong = ticks;
    if (rescue) {
        prefs_set_int("system.pw_rescue_fails", C_PREF_INT, prefs_get_int("system.pw_rescue_fails", 0) + 1);
        klog("Password: wrong in the emergency console (%d of %d tries left)", sudo_rescue_tries_left(), RESCUE_TRIES);
        return;
    }
    prefs_set_int("system.pw_fails", C_PREF_INT, fails);
    if (fails < LOCK_AFTER && wait_minutes[fails - 1])
        prefs_set_int("system.pw_wait_until", C_PREF_INT, wall_seconds() + wait_minutes[fails - 1] * 60);
    klog(fails >= LOCK_AFTER ? "Password: wrong %d times -- the PC is locked now" : "Password: wrong (%d times)", fails);
}
static void counted_right(void) {
    if (prefs_get_int("system.pw_fails", 0) || prefs_get_int("system.pw_rescue_fails", 0) || prefs_get_int("system.pw_wait_until", 0)) {
        prefs_set_int("system.pw_fails", C_PREF_INT, 0);
        prefs_set_int("system.pw_rescue_fails", C_PREF_INT, 0);
        prefs_set_int("system.pw_wait_until", C_PREF_INT, 0);
    }
}

/* The lock screen (user = who signs in) and the emergency console (user -1:
   a password with the sudo right): 1 = right, 0 = wrong, -1 = wait first
   (sudo_wait_seconds says how long), -2 = locked: only the emergency console
   may still try (sudo_rescue_check). Wrong ones count for the whole PC. */
int sudo_check_user(int user, const char *pw) {
    if (sudo_locked_out()) return -2;
    if (user >= 0 && !users_has_pw(user)) return 1;                 /* an account without a password */
    if ((last_wrong && ticks - last_wrong < 2000) || sudo_wait_seconds()) return -1;   /* no fast guessing */
    if (user >= 0 ? users_login_password(user, pw) : check_password(pw)) { counted_right(); return 1; }
    counted_wrong(0);
    return 0;
}
int sudo_check(const char *pw) { return sudo_check_user(-1, pw); }

/* Only the emergency console, after the PC got locked: 1 = right (all open
   again), 0 = wrong, -2 = no tries left (only a reset of the PC helps) */
int sudo_rescue_check(const char *pw) {
    if (!sudo_locked_out()) return sudo_check(pw) > 0;
    if (!sudo_rescue_tries_left()) return -2;
    if (last_wrong && ticks - last_wrong < 2000) return 0;
    if (check_password(pw)) { counted_right(); klog("Password: right in the emergency console -- unlocked"); return 1; }
    counted_wrong(1);
    return sudo_rescue_tries_left() ? 0 : -2;
}

/* SYS_SUDO: password (or 0), new password (or 0).
   0 = this program may now do sudo things for 5 minutes,
   1 = there is no password yet (give a new one), <0 = no */
i64 sudo_call(u64 *until, const char *pw, const char *new_pw) {
    if (!sudo_has_password()) {
        if (!new_pw) return 1;
        if (strlen(new_pw) < 4) return -C_EINVAL;
        set_password(new_pw);
        *until = ticks + 5 * 60 * 1000;
        return 0;
    }
    if (new_pw && users_count() && !(users_rights(users_current()) & C_RIGHT_SUDO)) {
        /* a user without the sudo right: may change only their own password, and gets no sudo by it */
        int me = users_current();
        if (users_has_pw(me)) {
            if (!pw) return -C_EPERM;
            if (sudo_locked_out()) return -C_EACCES;
            if ((last_wrong && ticks - last_wrong < 2000) || sudo_wait_seconds()) return -C_EAGAIN;
            if (!users_login_password(me, pw)) { counted_wrong(0); return -C_EPERM; }
            counted_right();
        }
        if (strlen(new_pw) < 4) return -C_EINVAL;
        set_password(new_pw);
        return 0;
    }
    if (*until > ticks && !pw) {
        if (new_pw) { if (strlen(new_pw) < 4) return -C_EINVAL; set_password(new_pw); }
        return 0;
    }
    if (!pw) return -C_EPERM;
    if (sudo_locked_out()) return -C_EACCES;                              /* locked: not even with the right one */
    if ((last_wrong && ticks - last_wrong < 2000) || sudo_wait_seconds()) return -C_EAGAIN;   /* no fast guessing */
    if (!check_password(pw)) {
        counted_wrong(0);
        return -C_EPERM;
    }
    counted_right();
    if (new_pw) { if (strlen(new_pw) < 4) return -C_EINVAL; set_password(new_pw); }
    *until = ticks + 5 * 60 * 1000;
    return 0;
}
