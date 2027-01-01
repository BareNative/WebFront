#include <webkit/webkit.h>
#include <dirent.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static pid_t find(const char* name) {
    DIR* d = opendir("/proc"); struct dirent* e; pid_t found = 0;
    while ((e = readdir(d))) { char p[300], b[600] = ""; snprintf(p, sizeof p, "/proc/%s/cmdline", e->d_name);
        FILE* f = fopen(p, "r"); if (!f) continue; size_t n = fread(b, 1, sizeof b - 1, f); b[n] = 0; fclose(f); if (strstr(b, name)) found = atoi(e->d_name); }
    closedir(d); return found;
}
static void loaded(WebKitWebView* v, WebKitLoadEvent e, gpointer done) { (void)v; if (e == WEBKIT_LOAD_FINISHED) *(int*)done = 1; }
int main(int c, char** v) {
    (void)c; gtk_init(); int done = 0; GtkWidget* w = gtk_window_new(); GtkWidget* view = webkit_web_view_new();
    gtk_window_set_child(GTK_WINDOW(w), view); g_signal_connect(view, "load-changed", G_CALLBACK(loaded), &done); gtk_window_present(GTK_WINDOW(w));
    webkit_web_view_load_html(WEBKIT_WEB_VIEW(view), "<p>hello", "http://127.0.0.1/");
    while (!done) g_main_context_iteration(NULL, TRUE);
    if (!strcmp(v[1], "return")) return 0;
    if (!strcmp(v[1], "destroy")) { gtk_window_destroy(GTK_WINDOW(w)); for (int i = 0; i < 20; ++i) { g_main_context_iteration(NULL, FALSE); usleep(1000); } return 0; }
    pid_t p = strcmp(v[1], "self") ? find(v[1]) : getpid(); char cmd[200];
    snprintf(cmd, sizeof cmd, "grep -E 'VmSize|VmRSS' /proc/%d/status | tr '\\n' ' '", p); if (system(cmd)) return 2;
    fflush(stdout); double t = now(); kill(p, atoi(v[2]));
    while (!kill(p, 0) && now() - t < 120) g_main_context_iteration(NULL, FALSE), usleep(5000);
    printf("%s %d signal %s gone after %.2f s\n", v[1], p, v[2], now() - t); return 0;
}
