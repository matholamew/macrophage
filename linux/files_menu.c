// "Shrink with macrophage" in the menu of Ubuntu's Files, for pictures on this computer. Files loads this by
// itself from its folder for extensions. It only starts macrophage with the names of the files.
#include <nautilus-extension.h>
#include <string.h>

typedef GObject Menu;
typedef GObjectClass MenuClass;
static void offers(NautilusMenuProviderInterface *i);
G_DEFINE_DYNAMIC_TYPE_EXTENDED(Menu, macrophage_menu, G_TYPE_OBJECT, 0, G_IMPLEMENT_INTERFACE_DYNAMIC(NAUTILUS_TYPE_MENU_PROVIDER, offers))
static void macrophage_menu_init(Menu *m) { (void)m; }
static void macrophage_menu_class_init(MenuClass *c) { (void)c; }
static void macrophage_menu_class_finalize(MenuClass *c) { (void)c; }

// The same kinds that macrophage reads.
static bool is_picture(NautilusFileInfo *f) {
    static const char *const kinds[] = { "image/png", "image/jpeg", "image/webp", "image/gif", "image/bmp", "image/tiff", "image/x-tga", "image/qoi", "image/heif", "image/heic" };
    for (size_t i = 0; i < G_N_ELEMENTS(kinds); i++) if (nautilus_file_info_is_mime_type(f, kinds[i])) return true;
    return false;
}

// Whether macrophage's settings say to stay out of this menu.
static bool unwanted(void) {
    g_autofree char *at = g_build_filename(g_get_user_config_dir(), "macrophage", "choices.txt", NULL), *all = NULL;
    return g_file_get_contents(at, &all, NULL, NULL) && strstr(all, "\nmenu 0\n");
}

static void picked(NautilusMenuItem *item, gpointer u) {
    (void)u;
    char **files = g_object_get_data(G_OBJECT(item), "files");
    g_autoptr(GStrvBuilder) b = g_strv_builder_new();
    g_strv_builder_add_many(b, "/usr/bin/macrophage", "--shrink", NULL);
    g_strv_builder_addv(b, (const char **)files);
    g_auto(GStrv) line = g_strv_builder_end(b);
    g_autoptr(GError) why = NULL;
    if (!g_spawn_async(NULL, line, NULL, G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, &why)) g_warning("macrophage: %s", why->message);
}

static GList *for_files(NautilusMenuProvider *p, GList *files) {
    (void)p;
    g_autoptr(GStrvBuilder) b = g_strv_builder_new();
    if (!files) return NULL;
    for (GList *l = files; l; l = l->next) {
        g_autoptr(GFile) at = nautilus_file_info_get_location(l->data);
        g_autofree char *path = g_file_get_path(at);
        if (!path || !is_picture(l->data)) return NULL;
        g_strv_builder_add(b, path);
    }
    if (unwanted()) return NULL;
    NautilusMenuItem *item = nautilus_menu_item_new("macrophage::shrink", "Shrink with macrophage", NULL, NULL);
    g_object_set_data_full(G_OBJECT(item), "files", g_strv_builder_end(b), (GDestroyNotify)g_strfreev);
    g_signal_connect(item, "activate", G_CALLBACK(picked), NULL);
    return g_list_append(NULL, item);
}
static void offers(NautilusMenuProviderInterface *i) { i->get_file_items = for_files; }

void nautilus_module_initialize(GTypeModule *m) { macrophage_menu_register_type(m); }
void nautilus_module_shutdown(void) {}
void nautilus_module_list_types(const GType **types, int *n) { static GType one[1]; one[0] = macrophage_menu_get_type(); *types = one; *n = 1; }
