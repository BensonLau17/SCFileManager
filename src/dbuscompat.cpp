// SCFileManager - Xfce / freedesktop D-Bus 兼容服务
// SPDX-License-Identifier: MIT
//
// 移除 Thunar 之后，xfdesktop、面板插件与 exo-open 仍然会调用 Thunar 的
// D-Bus 接口。这个无界面服务占用同名总线名，把“显示”类请求转发给
// SCFileManager 主程序，文件与回收站操作直接用 GIO 完成。
//
// 占用总线名：
//   org.xfce.Thunar
//   org.xfce.FileManager
//   org.freedesktop.FileManager1
//
// 用法：
//   scfm-dbus-service            前台运行（D-Bus 激活）
//   scfm-dbus-service --daemon   后台运行（xfce4-session 启动项）

#include <gio/gio.h>
#include <glib.h>
#include <glib-unix.h>

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "scm.h"
#include "trashstore.h"

#define SCM_COMPAT_VERSION "1.0.0"
#define FM_BINARY "SCFileManager"
#define GUI_DEST "org.sciencelinux.SCFileManager"
#define GUI_PATH "/org/sciencelinux/SCFileManager"
#define GUI_IFACE "org.sciencelinux.SCFileManager"

static GMainLoop *loop = NULL;
static GDBusConnection *conn_ref = NULL;
static GFileMonitor *trash_monitor = NULL;
static gboolean got_primary = FALSE;

/* ------------------------------------------------------------------ 工具 -- */

static GFile *to_file(const char *s)
{
    if (s == NULL || *s == '\0') {
        return NULL;
    }
    if (strstr(s, "://") != NULL) {
        return g_file_new_for_uri(s);
    }
    return g_file_new_for_path(s);
}

static void spawn_argv(char **argv, const char *cwd)
{
    GError *err = NULL;
    g_spawn_async(cwd, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, &err);
    if (err != NULL) {
        g_warning("无法启动 %s: %s", argv[0], err->message);
        g_clear_error(&err);
    }
}

static void spawn_open(const char *target)
{
    char *argv[3];
    if (target == NULL || *target == '\0') {
        return;
    }
    argv[0] = (char *)FM_BINARY;
    argv[1] = (char *)target;
    argv[2] = NULL;
    spawn_argv(argv, NULL);
}

typedef struct {
    char **argv;   /* 主程序不可用时的后备启动参数 */
} ForwardCtx;

static void on_forward_done(GObject *source, GAsyncResult *res, gpointer data)
{
    GError *err = NULL;
    auto *ctx = static_cast<ForwardCtx *>(data);
    g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), res, &err);
    if (err != NULL) {
        /* 主程序没在运行：按等价命令行拉起。 */
        if (ctx != NULL && ctx->argv != NULL) {
            spawn_argv(ctx->argv, NULL);
        }
        g_clear_error(&err);
    }
    if (ctx != NULL) {
        g_strfreev(ctx->argv);
        g_free(ctx);
    }
}

/* 调用主程序的接口；argv 为 NULL 表示不准备后备方案。 */
static void gui_call(const char *method, GVariant *params, char **argv)
{
    if (conn_ref == NULL) {
        if (argv != NULL) {
            spawn_argv(argv, NULL);
            g_strfreev(argv);
        }
        if (params != NULL) {
            g_variant_unref(g_variant_ref_sink(params));
        }
        return;
    }
    ForwardCtx *ctx = g_new0(ForwardCtx, 1);
    ctx->argv = argv;
    g_dbus_connection_call(conn_ref, GUI_DEST, GUI_PATH, GUI_IFACE, method, params,
                           NULL, G_DBUS_CALL_FLAGS_NONE, 8000, NULL,
                           on_forward_done, ctx);
}

static char **argv_new(const char *first, ...)
{
    GPtrArray *arr = g_ptr_array_new();
    va_list ap;
    const char *item = first;
    va_start(ap, first);
    while (item != NULL) {
        g_ptr_array_add(arr, g_strdup(item));
        item = va_arg(ap, const char *);
    }
    va_end(ap);
    g_ptr_array_add(arr, NULL);
    return (char **)g_ptr_array_free(arr, FALSE);
}

static gboolean remove_recursively(GFile *file)
{
    GError *err = NULL;
    GFileInfo *info = g_file_query_info(file, G_FILE_ATTRIBUTE_STANDARD_TYPE,
                                        G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, &err);
    if (info == NULL) {
        g_clear_error(&err);
        return FALSE;
    }
    const gboolean is_dir = g_file_info_get_file_type(info) == G_FILE_TYPE_DIRECTORY;
    g_object_unref(info);

    if (is_dir) {
        GFileEnumerator *en = g_file_enumerate_children(
            file, G_FILE_ATTRIBUTE_STANDARD_NAME, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
            NULL, &err);
        if (en != NULL) {
            while (TRUE) {
                GFileInfo *child_info = g_file_enumerator_next_file(en, NULL, &err);
                if (child_info == NULL) {
                    g_clear_error(&err);
                    break;
                }
                const char *name = g_file_info_get_name(child_info);
                GFile *child = name != NULL ? g_file_resolve_relative_path(file, name) : NULL;
                g_object_unref(child_info);
                if (child != NULL) {
                    remove_recursively(child);
                    g_object_unref(child);
                }
            }
            g_file_enumerator_close(en, NULL, NULL);
            g_object_unref(en);
        } else {
            g_clear_error(&err);
        }
    }

    err = NULL;
    const gboolean ok = g_file_delete(file, NULL, &err);
    g_clear_error(&err);
    return ok;
}

static gboolean copy_recursive(GFile *src, GFile *dest, gboolean overwrite)
{
    if (src == NULL || dest == NULL) {
        return FALSE;
    }
    GError *err = NULL;
    GFileInfo *info = g_file_query_info(src, G_FILE_ATTRIBUTE_STANDARD_TYPE,
                                        G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, &err);
    if (info == NULL) {
        g_clear_error(&err);
        return FALSE;
    }
    const gboolean is_dir = g_file_info_get_file_type(info) == G_FILE_TYPE_DIRECTORY;
    g_object_unref(info);

    if (!is_dir) {
        const GFileCopyFlags flags = overwrite
                                         ? static_cast<GFileCopyFlags>(G_FILE_COPY_OVERWRITE
                                                                       | G_FILE_COPY_ALL_METADATA)
                                         : G_FILE_COPY_ALL_METADATA;
        const gboolean ok = g_file_copy(src, dest, flags, NULL, NULL, NULL, &err);
        g_clear_error(&err);
        return ok;
    }

    if (!g_file_make_directory(dest, NULL, &err)) {
        if (err != NULL && err->code != G_IO_ERROR_EXISTS) {
            g_clear_error(&err);
            return FALSE;
        }
        g_clear_error(&err);
    }

    GFileEnumerator *en = g_file_enumerate_children(
        src, G_FILE_ATTRIBUTE_STANDARD_NAME, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, &err);
    if (en == NULL) {
        g_clear_error(&err);
        return FALSE;
    }
    gboolean ok = TRUE;
    while (ok) {
        GFileInfo *child_info = g_file_enumerator_next_file(en, NULL, &err);
        if (child_info == NULL) {
            g_clear_error(&err);
            break;
        }
        const char *name = g_file_info_get_name(child_info);
        GFile *child_src = name != NULL ? g_file_resolve_relative_path(src, name) : NULL;
        GFile *child_dest = name != NULL ? g_file_resolve_relative_path(dest, name) : NULL;
        g_object_unref(child_info);
        if (child_src != NULL && child_dest != NULL) {
            ok = copy_recursive(child_src, child_dest, overwrite);
        }
        if (child_src != NULL) {
            g_object_unref(child_src);
        }
        if (child_dest != NULL) {
            g_object_unref(child_dest);
        }
    }
    g_file_enumerator_close(en, NULL, NULL);
    g_object_unref(en);
    return ok;
}

static void emit_trash_changed(void)
{
    if (conn_ref == NULL) {
        return;
    }
    g_dbus_connection_emit_signal(conn_ref, NULL, "/org/xfce/FileManager",
                                  "org.xfce.Trash", "TrashChanged", NULL, NULL);
}

static void on_trash_changed(GFileMonitor *monitor, GFile *file, GFile *other,
                             GFileMonitorEvent event, gpointer data)
{
    (void)monitor;
    (void)file;
    (void)other;
    (void)event;
    (void)data;
    emit_trash_changed();
}

static void launch_uris(char **uris)
{
    for (int i = 0; uris != NULL && uris[i] != NULL; ++i) {
        GError *err = NULL;
        g_app_info_launch_default_for_uri(uris[i], NULL, &err);
        g_clear_error(&err);
    }
}

/* D-Bus 方法参数是一个元组，按位置取子值；用字典查找会失败。 */
static char *arg_str(GVariant *params, gsize index)
{
    char *out = NULL;
    GVariant *child = g_variant_get_child_value(params, index);
    if (child != NULL && g_variant_is_of_type(child, G_VARIANT_TYPE_STRING)) {
        out = g_strdup(g_variant_get_string(child, NULL));
    }
    if (child != NULL) {
        g_variant_unref(child);
    }
    return out;
}

static char **arg_strv(GVariant *params, gsize index)
{
    char **out = NULL;
    GVariant *child = g_variant_get_child_value(params, index);
    if (child != NULL && g_variant_is_of_type(child, G_VARIANT_TYPE("as"))) {
        out = g_variant_dup_strv(child, NULL);
    }
    if (child != NULL) {
        g_variant_unref(child);
    }
    return out;
}

static void gui_open_one(const char *uri)
{
    GVariantBuilder builder;
    g_variant_builder_init(&builder, G_VARIANT_TYPE("as"));
    g_variant_builder_add(&builder, "s", uri != NULL ? uri : "");
    gui_call("Open", g_variant_new("(as)", &builder),
             argv_new(FM_BINARY, uri != NULL ? uri : "", NULL));
}

static void gui_open_and_select(const char *uri, const char *name)
{
    gui_call("OpenAndSelect",
             g_variant_new("(ss)", uri != NULL ? uri : "", name != NULL ? name : ""),
             argv_new(FM_BINARY, uri != NULL ? uri : "", NULL));
}

/* --------------------------------------------------------- org.xfce.Trash -- */

static void handle_trash(const char *method, GVariant *params,
                         GDBusMethodInvocation *invocation)
{
    if (g_strcmp0(method, "QueryTrash") == 0) {
        g_dbus_method_invocation_return_value(
            invocation, g_variant_new("(b)", !trashstore::isEmpty()));
        return;
    }
    if (g_strcmp0(method, "MoveToTrash") == 0) {
        char **files = arg_strv(params, 0);
        for (int i = 0; files != NULL && files[i] != NULL; ++i) {
            QString error;
            if (!trashstore::moveToTrash(scm::toUri(QString::fromUtf8(files[i])), &error)) {
                g_warning("移到回收站失败 %s: %s", files[i],
                          error.toUtf8().constData());
            }
        }
        g_strfreev(files);
        emit_trash_changed();
        g_dbus_method_invocation_return_value(invocation, NULL);
        return;
    }
    if (g_strcmp0(method, "EmptyTrash") == 0) {
        QString error;
        trashstore::empty(&error);
        g_dbus_method_invocation_return_value(invocation, NULL);
        return;
    }
    if (g_strcmp0(method, "DisplayTrash") == 0) {
        gui_open_one("trash:///");
        g_dbus_method_invocation_return_value(invocation, NULL);
        return;
    }
    g_dbus_method_invocation_return_error(invocation, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD,
                                          "未知方法 %s", method);
}

/* --------------------------------------------------- org.xfce.FileManager -- */

static void handle_fm(const char *method, GVariant *params,
                      GDBusMethodInvocation *invocation)
{
    if (g_strcmp0(method, "DisplayFolder") == 0) {
        char *uri = arg_str(params, 0);
        gui_open_one(uri);
        g_free(uri);
        g_dbus_method_invocation_return_value(invocation, NULL);
        return;
    }
    if (g_strcmp0(method, "DisplayFolderAndSelect") == 0) {
        char *uri = arg_str(params, 0);
        char *name = arg_str(params, 1);
        gui_open_and_select(uri, name);
        g_free(uri);
        g_free(name);
        g_dbus_method_invocation_return_value(invocation, NULL);
        return;
    }
    if (g_strcmp0(method, "DisplayFileProperties") == 0) {
        char *uri = arg_str(params, 0);
        gui_call("ShowProperties", g_variant_new("(s)", uri != NULL ? uri : ""),
                 argv_new(FM_BINARY, uri != NULL ? uri : "", NULL));
        g_free(uri);
        g_dbus_method_invocation_return_value(invocation, NULL);
        return;
    }
    if (g_strcmp0(method, "DisplayPreferencesDialog") == 0) {
        gui_call("ShowPreferences", g_variant_new("(s)", ""),
                 argv_new(FM_BINARY, "--show-pref", NULL));
        g_dbus_method_invocation_return_value(invocation, NULL);
        return;
    }
    if (g_strcmp0(method, "Launch") == 0) {
        char *uri = arg_str(params, 0);
        GError *err = NULL;
        g_app_info_launch_default_for_uri(uri != NULL ? uri : "", NULL, &err);
        g_clear_error(&err);
        g_free(uri);
        g_dbus_method_invocation_return_value(invocation, NULL);
        return;
    }
    if (g_strcmp0(method, "Execute") == 0) {
        char **files = arg_strv(params, 2);
        launch_uris(files);
        g_strfreev(files);
        g_dbus_method_invocation_return_value(invocation, NULL);
        return;
    }
    if (g_strcmp0(method, "LaunchFiles") == 0) {
        char **files = arg_strv(params, 1);
        launch_uris(files);
        g_strfreev(files);
        g_dbus_method_invocation_return_value(invocation, NULL);
        return;
    }
    if (g_strcmp0(method, "RenameFile") == 0) {
        char *path = arg_str(params, 0);
        GFile *f = to_file(path);
        GFile *p = f != NULL ? g_file_get_parent(f) : NULL;
        char *parent_uri = p != NULL ? g_file_get_uri(p) : NULL;
        char *base = f != NULL ? g_file_get_basename(f) : NULL;
        if (parent_uri != NULL && base != NULL) {
            gui_open_and_select(parent_uri, base);
        }
        g_free(parent_uri);
        g_free(base);
        if (p != NULL) {
            g_object_unref(p);
        }
        if (f != NULL) {
            g_object_unref(f);
        }
        g_free(path);
        g_dbus_method_invocation_return_value(invocation, NULL);
        return;
    }
    if (g_strcmp0(method, "CopyTo") == 0) {
        char **sources = arg_strv(params, 1);
        char **targets = arg_strv(params, 2);
        for (int i = 0; sources != NULL && sources[i] != NULL; ++i) {
            GFile *src = to_file(sources[i]);
            GFile *dest = to_file(targets != NULL && targets[i] != NULL ? targets[i] : NULL);
            if (src != NULL && dest != NULL) {
                copy_recursive(src, dest, TRUE);
            }
            if (src != NULL) {
                g_object_unref(src);
            }
            if (dest != NULL) {
                g_object_unref(dest);
            }
        }
        g_strfreev(sources);
        g_strfreev(targets);
        g_dbus_method_invocation_return_value(invocation, NULL);
        return;
    }
    if (g_strcmp0(method, "CopyInto") == 0 || g_strcmp0(method, "MoveInto") == 0
        || g_strcmp0(method, "LinkInto") == 0) {
        char **sources = arg_strv(params, 1);
        char *target = arg_str(params, 2);
        GFile *dir = to_file(target);
        for (int i = 0; sources != NULL && sources[i] != NULL && dir != NULL; ++i) {
            GFile *src = to_file(sources[i]);
            char *base = src != NULL ? g_file_get_basename(src) : NULL;
            GFile *dest = base != NULL ? g_file_resolve_relative_path(dir, base) : NULL;
            GError *err = NULL;
            if (src != NULL && dest != NULL) {
                if (g_strcmp0(method, "CopyInto") == 0) {
                    copy_recursive(src, dest, TRUE);
                } else if (g_strcmp0(method, "MoveInto") == 0) {
                    g_file_move(src, dest, G_FILE_COPY_OVERWRITE, NULL, NULL, NULL, &err);
                } else {
                    char *src_path = g_file_get_path(src);
                    char *dest_path = g_file_get_path(dest);
                    if (src_path != NULL && dest_path != NULL) {
                        g_file_make_symbolic_link(dest, src_path, NULL, &err);
                    }
                    g_free(src_path);
                    g_free(dest_path);
                }
                g_clear_error(&err);
            }
            g_free(base);
            if (src != NULL) {
                g_object_unref(src);
            }
            if (dest != NULL) {
                g_object_unref(dest);
            }
        }
        g_strfreev(sources);
        g_free(target);
        if (dir != NULL) {
            g_object_unref(dir);
        }
        g_dbus_method_invocation_return_value(invocation, NULL);
        return;
    }
    if (g_strcmp0(method, "UnlinkFiles") == 0) {
        char **files = arg_strv(params, 1);
        for (int i = 0; files != NULL && files[i] != NULL; ++i) {
            GFile *f = to_file(files[i]);
            if (f != NULL) {
                remove_recursively(f);
                g_object_unref(f);
            }
        }
        g_strfreev(files);
        g_dbus_method_invocation_return_value(invocation, NULL);
        return;
    }
    if (g_strcmp0(method, "CreateFile") == 0) {
        char *parent = arg_str(params, 0);
        GFile *dir = to_file(parent);
        if (dir != NULL) {
            GFile *file = g_file_resolve_relative_path(dir, "新建文件.txt");
            if (file != NULL) {
                GError *err = NULL;
                g_file_create(file, G_FILE_CREATE_NONE, NULL, &err);
                g_clear_error(&err);
                g_object_unref(file);
            }
            g_object_unref(dir);
        }
        g_free(parent);
        g_dbus_method_invocation_return_value(invocation, NULL);
        return;
    }
    if (g_strcmp0(method, "CreateFileFromTemplate") == 0) {
        char *parent = arg_str(params, 0);
        char *template_uri = arg_str(params, 1);
        GFile *dir = to_file(parent);
        GFile *tpl = to_file(template_uri);
        if (dir != NULL && tpl != NULL) {
            char *base = g_file_get_basename(tpl);
            GFile *dest = base != NULL ? g_file_resolve_relative_path(dir, base) : NULL;
            if (dest != NULL) {
                GError *err = NULL;
                g_file_copy(tpl, dest, G_FILE_COPY_OVERWRITE, NULL, NULL, NULL, &err);
                g_clear_error(&err);
                g_object_unref(dest);
            }
            g_free(base);
        }
        if (dir != NULL) {
            g_object_unref(dir);
        }
        if (tpl != NULL) {
            g_object_unref(tpl);
        }
        g_free(parent);
        g_free(template_uri);
        g_dbus_method_invocation_return_value(invocation, NULL);
        return;
    }
    if (g_strcmp0(method, "DisplayApplicationChooserDialog") == 0) {
        /* 主程序没有等价的独立对话框：直接打开所在目录。 */
        char *uri = arg_str(params, 0);
        GFile *f = to_file(uri);
        GFile *p = f != NULL ? g_file_get_parent(f) : NULL;
        char *parent_uri = p != NULL ? g_file_get_uri(p) : NULL;
        if (parent_uri != NULL) {
            gui_open_one(parent_uri);
        }
        g_free(parent_uri);
        if (p != NULL) {
            g_object_unref(p);
        }
        if (f != NULL) {
            g_object_unref(f);
        }
        g_free(uri);
        g_dbus_method_invocation_return_value(invocation, NULL);
        return;
    }

    g_dbus_method_invocation_return_error(invocation, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD,
                                          "未知方法 %s", method);
}

/* -------------------------------------------------------- org.xfce.Thunar -- */

static void handle_thunar(const char *method, GVariant *params,
                          GDBusMethodInvocation *invocation)
{
    if (g_strcmp0(method, "BulkRename") == 0) {
        char *wd = arg_str(params, 0);
        char **files = arg_strv(params, 1);

        GVariantBuilder builder;
        g_variant_builder_init(&builder, G_VARIANT_TYPE("as"));
        for (int i = 0; files != NULL && files[i] != NULL; ++i) {
            g_variant_builder_add(&builder, "s", files[i]);
        }
        gui_call("BulkRename",
                 g_variant_new("(sas)", wd != NULL ? wd : "", &builder),
                 argv_new(FM_BINARY, wd != NULL ? wd : "", NULL));
        g_strfreev(files);
        g_free(wd);
        g_dbus_method_invocation_return_value(invocation, NULL);
        return;
    }
    if (g_strcmp0(method, "Terminate") == 0) {
        g_dbus_method_invocation_return_value(invocation, NULL);
        if (loop != NULL) {
            g_main_loop_quit(loop);
        }
        return;
    }
    g_dbus_method_invocation_return_error(invocation, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD,
                                          "未知方法 %s", method);
}

/* ------------------------------------------- org.freedesktop.FileManager1 -- */

static void handle_fm1(const char *method, GVariant *params,
                       GDBusMethodInvocation *invocation)
{
    char **uris = arg_strv(params, 0);

    if (g_strcmp0(method, "ShowFolders") == 0) {
        GVariantBuilder builder;
        g_variant_builder_init(&builder, G_VARIANT_TYPE("as"));
        for (int i = 0; uris != NULL && uris[i] != NULL; ++i) {
            g_variant_builder_add(&builder, "s", uris[i]);
        }
        gui_call("Open", g_variant_new("(as)", &builder),
                 argv_new(FM_BINARY, uris != NULL && uris[0] != NULL ? uris[0] : "", NULL));
        g_strfreev(uris);
        g_dbus_method_invocation_return_value(invocation, NULL);
        return;
    }
    if (g_strcmp0(method, "ShowItems") == 0) {
        if (uris != NULL && uris[0] != NULL) {
            GFile *f = to_file(uris[0]);
            GFile *p = f != NULL ? g_file_get_parent(f) : NULL;
            char *parent_uri = p != NULL ? g_file_get_uri(p) : NULL;
            char *base = f != NULL ? g_file_get_basename(f) : NULL;
            if (parent_uri != NULL && base != NULL) {
                gui_open_and_select(parent_uri, base);
            }
            g_free(parent_uri);
            g_free(base);
            if (p != NULL) {
                g_object_unref(p);
            }
            if (f != NULL) {
                g_object_unref(f);
            }
        }
        g_strfreev(uris);
        g_dbus_method_invocation_return_value(invocation, NULL);
        return;
    }
    if (g_strcmp0(method, "ShowItemProperties") == 0) {
        if (uris != NULL && uris[0] != NULL) {
            gui_call("ShowProperties", g_variant_new("(s)", uris[0]),
                     argv_new(FM_BINARY, uris[0], NULL));
        }
        g_strfreev(uris);
        g_dbus_method_invocation_return_value(invocation, NULL);
        return;
    }
    g_strfreev(uris);
    g_dbus_method_invocation_return_error(invocation, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD,
                                          "未知方法 %s", method);
}

/* ------------------------------------------------------------- 内省 XML -- */

static const char XML_FM[] =
    "<node>"
    "  <interface name='org.xfce.FileManager'>"
    "    <method name='DisplayApplicationChooserDialog'>"
    "      <arg name='uri' type='s' direction='in'/>"
    "      <arg name='open' type='b' direction='in'/>"
    "      <arg name='preselect_default_checkbox' type='b' direction='in'/>"
    "      <arg name='display' type='s' direction='in'/>"
    "      <arg name='startup_id' type='s' direction='in'/>"
    "    </method>"
    "    <method name='DisplayFolder'>"
    "      <arg name='uri' type='s' direction='in'/>"
    "      <arg name='display' type='s' direction='in'/>"
    "      <arg name='startup_id' type='s' direction='in'/>"
    "    </method>"
    "    <method name='DisplayFolderAndSelect'>"
    "      <arg name='uri' type='s' direction='in'/>"
    "      <arg name='filename' type='s' direction='in'/>"
    "      <arg name='display' type='s' direction='in'/>"
    "      <arg name='startup_id' type='s' direction='in'/>"
    "    </method>"
    "    <method name='DisplayFileProperties'>"
    "      <arg name='uri' type='s' direction='in'/>"
    "      <arg name='display' type='s' direction='in'/>"
    "      <arg name='startup_id' type='s' direction='in'/>"
    "    </method>"
    "    <method name='Launch'>"
    "      <arg name='uri' type='s' direction='in'/>"
    "      <arg name='display' type='s' direction='in'/>"
    "      <arg name='startup_id' type='s' direction='in'/>"
    "    </method>"
    "    <method name='Execute'>"
    "      <arg name='working_directory' type='s' direction='in'/>"
    "      <arg name='uri' type='s' direction='in'/>"
    "      <arg name='files' type='as' direction='in'/>"
    "      <arg name='display' type='s' direction='in'/>"
    "      <arg name='startup_id' type='s' direction='in'/>"
    "    </method>"
    "    <method name='DisplayPreferencesDialog'>"
    "      <arg name='display' type='s' direction='in'/>"
    "      <arg name='startup_id' type='s' direction='in'/>"
    "    </method>"
    "    <method name='CopyTo'>"
    "      <arg name='working_directory' type='s' direction='in'/>"
    "      <arg name='source_filenames' type='as' direction='in'/>"
    "      <arg name='target_filenames' type='as' direction='in'/>"
    "      <arg name='display' type='s' direction='in'/>"
    "      <arg name='startup_id' type='s' direction='in'/>"
    "    </method>"
    "    <method name='CopyInto'>"
    "      <arg name='working_directory' type='s' direction='in'/>"
    "      <arg name='source_filenames' type='as' direction='in'/>"
    "      <arg name='target_filename' type='s' direction='in'/>"
    "      <arg name='display' type='s' direction='in'/>"
    "      <arg name='startup_id' type='s' direction='in'/>"
    "    </method>"
    "    <method name='MoveInto'>"
    "      <arg name='working_directory' type='s' direction='in'/>"
    "      <arg name='source_filenames' type='as' direction='in'/>"
    "      <arg name='target_filename' type='s' direction='in'/>"
    "      <arg name='display' type='s' direction='in'/>"
    "      <arg name='startup_id' type='s' direction='in'/>"
    "    </method>"
    "    <method name='LinkInto'>"
    "      <arg name='working_directory' type='s' direction='in'/>"
    "      <arg name='source_filenames' type='as' direction='in'/>"
    "      <arg name='target_filename' type='s' direction='in'/>"
    "      <arg name='display' type='s' direction='in'/>"
    "      <arg name='startup_id' type='s' direction='in'/>"
    "    </method>"
    "    <method name='UnlinkFiles'>"
    "      <arg name='working_directory' type='s' direction='in'/>"
    "      <arg name='filenames' type='as' direction='in'/>"
    "      <arg name='display' type='s' direction='in'/>"
    "      <arg name='startup_id' type='s' direction='in'/>"
    "    </method>"
    "    <method name='LaunchFiles'>"
    "      <arg name='working_directory' type='s' direction='in'/>"
    "      <arg name='filenames' type='as' direction='in'/>"
    "      <arg name='display' type='s' direction='in'/>"
    "      <arg name='startup_id' type='s' direction='in'/>"
    "    </method>"
    "    <method name='RenameFile'>"
    "      <arg name='filename' type='s' direction='in'/>"
    "      <arg name='display' type='s' direction='in'/>"
    "      <arg name='startup_id' type='s' direction='in'/>"
    "    </method>"
    "    <method name='CreateFile'>"
    "      <arg name='parent_directory' type='s' direction='in'/>"
    "      <arg name='content_type' type='s' direction='in'/>"
    "      <arg name='display' type='s' direction='in'/>"
    "      <arg name='startup_id' type='s' direction='in'/>"
    "    </method>"
    "    <method name='CreateFileFromTemplate'>"
    "      <arg name='parent_directory' type='s' direction='in'/>"
    "      <arg name='template_uri' type='s' direction='in'/>"
    "      <arg name='display' type='s' direction='in'/>"
    "      <arg name='startup_id' type='s' direction='in'/>"
    "    </method>"
    "  </interface>"
    "</node>";

static const char XML_THUNAR[] =
    "<node>"
    "  <interface name='org.xfce.Thunar'>"
    "    <method name='BulkRename'>"
    "      <arg name='working_directory' type='s' direction='in'/>"
    "      <arg name='filenames' type='as' direction='in'/>"
    "      <arg name='standalone' type='b' direction='in'/>"
    "      <arg name='display' type='s' direction='in'/>"
    "      <arg name='startup_id' type='s' direction='in'/>"
    "    </method>"
    "    <method name='Terminate'/>"
    "  </interface>"
    "</node>";

static const char XML_TRASH[] =
    "<node>"
    "  <interface name='org.xfce.Trash'>"
    "    <method name='DisplayTrash'>"
    "      <arg name='display' type='s' direction='in'/>"
    "      <arg name='startup_id' type='s' direction='in'/>"
    "    </method>"
    "    <method name='EmptyTrash'>"
    "      <arg name='display' type='s' direction='in'/>"
    "      <arg name='startup_id' type='s' direction='in'/>"
    "    </method>"
    "    <method name='MoveToTrash'>"
    "      <arg name='filenames' type='as' direction='in'/>"
    "      <arg name='display' type='s' direction='in'/>"
    "      <arg name='startup_id' type='s' direction='in'/>"
    "    </method>"
    "    <method name='QueryTrash'>"
    "      <arg name='full' type='b' direction='out'/>"
    "    </method>"
    "    <signal name='TrashChanged'/>"
    "  </interface>"
    "</node>";

static const char XML_FM1[] =
    "<node>"
    "  <interface name='org.freedesktop.FileManager1'>"
    "    <method name='ShowFolders'>"
    "      <arg name='URIs' type='as' direction='in'/>"
    "      <arg name='StartupId' type='s' direction='in'/>"
    "    </method>"
    "    <method name='ShowItems'>"
    "      <arg name='URIs' type='as' direction='in'/>"
    "      <arg name='StartupId' type='s' direction='in'/>"
    "    </method>"
    "    <method name='ShowItemProperties'>"
    "      <arg name='URIs' type='as' direction='in'/>"
    "      <arg name='StartupId' type='s' direction='in'/>"
    "    </method>"
    "  </interface>"
    "</node>";

/* ------------------------------------------------------------- D-Bus 装配 -- */

static void on_method_call(GDBusConnection *connection, const char *sender,
                           const char *object_path, const char *interface_name,
                           const char *method_name, GVariant *parameters,
                           GDBusMethodInvocation *invocation, gpointer user_data)
{
    (void)connection;
    (void)sender;
    (void)object_path;
    (void)user_data;

    if (g_strcmp0(interface_name, "org.xfce.FileManager") == 0) {
        handle_fm(method_name, parameters, invocation);
    } else if (g_strcmp0(interface_name, "org.xfce.Thunar") == 0) {
        handle_thunar(method_name, parameters, invocation);
    } else if (g_strcmp0(interface_name, "org.xfce.Trash") == 0) {
        handle_trash(method_name, parameters, invocation);
    } else if (g_strcmp0(interface_name, "org.freedesktop.FileManager1") == 0) {
        handle_fm1(method_name, parameters, invocation);
    } else {
        g_dbus_method_invocation_return_error(invocation, G_DBUS_ERROR,
                                              G_DBUS_ERROR_UNKNOWN_INTERFACE,
                                              "未知接口 %s", interface_name);
    }
}

static const GDBusInterfaceVTable vtable = {on_method_call, NULL, NULL, {0}};

static void register_objects(GDBusConnection *conn)
{
    GError *err = NULL;
    GDBusNodeInfo *node;

    conn_ref = conn;

    const struct {
        const char *xml;
        const char *path;
    } specs[] = {
        {XML_FM, "/org/xfce/FileManager"},
        {XML_THUNAR, "/org/xfce/FileManager"},
        {XML_TRASH, "/org/xfce/FileManager"},
        {XML_FM1, "/org/freedesktop/FileManager1"},
    };

    for (size_t i = 0; i < G_N_ELEMENTS(specs); ++i) {
        node = g_dbus_node_info_new_for_xml(specs[i].xml, &err);
        if (node == NULL) {
            g_warning("接口 XML 解析失败: %s", err != NULL ? err->message : "未知错误");
            g_clear_error(&err);
            continue;
        }
        g_dbus_connection_register_object(conn, specs[i].path, node->interfaces[0],
                                          &vtable, NULL, NULL, NULL);
        g_dbus_node_info_unref(node);
    }

    const QString trashDir = trashstore::filesDir();
    g_mkdir_with_parents(trashDir.toUtf8().constData(), 0700);
    GFile *trash = g_file_new_for_path(trashDir.toUtf8().constData());
    trash_monitor = g_file_monitor_directory(trash, G_FILE_MONITOR_WATCH_MOVES, NULL, &err);
    if (trash_monitor != NULL) {
        g_signal_connect(trash_monitor, "changed", G_CALLBACK(on_trash_changed), NULL);
    } else {
        g_clear_error(&err);
    }
    g_object_unref(trash);
}

static void on_bus_acquired(GDBusConnection *conn, const char *name, gpointer data)
{
    (void)name;
    (void)data;
    register_objects(conn);
}

// 总线名占用成功。记下主名 org.xfce.Thunar 是否到手——
// 它是判断“本进程是否为唯一服务者”的依据。
static void on_name_acquired(GDBusConnection *conn, const char *name, gpointer data)
{
    (void)conn;
    (void)data;
    if (g_strcmp0(name, "org.xfce.Thunar") == 0) {
        got_primary = TRUE;
    }
}

// 总线名丢失。若主名从未到手，说明已有另一个实例在服务，直接退出，
// 避免两个实例同时响应 D-Bus 调用。
static void on_name_lost(GDBusConnection *conn, const char *name, gpointer data)
{
    (void)conn;
    (void)data;
    if (g_strcmp0(name, "org.xfce.Thunar") == 0 && !got_primary) {
        g_message("已有另一个实例在服务，退出");
        exit(0);
    }
}

// SIGTERM / SIGINT 处理：退出主循环，让 main 正常收尾。
static gboolean on_term(gpointer data)
{
    (void)data;
    if (loop != NULL) {
        g_main_loop_quit(loop);
    }
    return FALSE;
}

// 服务入口。--daemon 时 fork 后父进程立即退出，
// 子进程 setsid 脱离控制终端，由 D-Bus 激活机制按需拉起。
// 三个总线名都用 DO_NOT_QUEUE：抢不到就立刻失败，不排队等待。
int main(int argc, char **argv)
{
    gboolean daemon = FALSE;

    for (int i = 1; i < argc; ++i) {
        if (g_strcmp0(argv[i], "--daemon") == 0 || g_strcmp0(argv[i], "-d") == 0) {
            daemon = TRUE;
        } else if (g_strcmp0(argv[i], "--version") == 0) {
            g_print("scfm-dbus-service %s\n", SCM_COMPAT_VERSION);
            return 0;
        } else if (g_strcmp0(argv[i], "--help") == 0) {
            g_print("用法: scfm-dbus-service [--daemon]\n");
            return 0;
        }
    }

    if (daemon) {
        const pid_t pid = fork();
        if (pid < 0) {
            return 1;
        }
        if (pid > 0) {
            return 0; /* 父进程立即退出 */
        }
        setsid();
    }

    loop = g_main_loop_new(NULL, FALSE);
    g_unix_signal_add(SIGTERM, on_term, NULL);
    g_unix_signal_add(SIGINT, on_term, NULL);

    g_bus_own_name(G_BUS_TYPE_SESSION, "org.xfce.Thunar",
                   G_BUS_NAME_OWNER_FLAGS_DO_NOT_QUEUE, on_bus_acquired,
                   on_name_acquired, on_name_lost, NULL, NULL);
    g_bus_own_name(G_BUS_TYPE_SESSION, "org.xfce.FileManager",
                   G_BUS_NAME_OWNER_FLAGS_DO_NOT_QUEUE, on_bus_acquired,
                   on_name_acquired, on_name_lost, NULL, NULL);
    g_bus_own_name(G_BUS_TYPE_SESSION, "org.freedesktop.FileManager1",
                   G_BUS_NAME_OWNER_FLAGS_DO_NOT_QUEUE, on_bus_acquired,
                   on_name_acquired, on_name_lost, NULL, NULL);

    g_main_loop_run(loop);
    g_main_loop_unref(loop);
    return 0;
}
