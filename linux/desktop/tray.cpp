#include "tray.hpp"

#include <dlfcn.h>

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

namespace tray {
namespace {

// Minimal libdbus-1 ABI so pocketnt-desktop links no D-Bus library at build time.
struct DBusConnection;
struct DBusMessage;
struct alignas(8) DBusError { uint8_t raw[64]; };
struct alignas(8) DBusMessageIter { uint8_t raw[128]; };
using dbus_bool_t = uint32_t;
enum DBusBusType { DBUS_BUS_SESSION = 0 };
enum DBusHandlerResult { DBUS_HANDLER_RESULT_HANDLED = 0, DBUS_HANDLER_RESULT_NOT_YET_HANDLED = 1 };
struct DBusObjectPathVTable {
    void (*unregister_function)(DBusConnection*, void*);
    DBusHandlerResult (*message_function)(DBusConnection*, DBusMessage*, void*);
    void (*pad[4])(void);
};

constexpr int kByte = 'y', kBool = 'b', kInt32 = 'i', kUint32 = 'u', kString = 's', kObjPath = 'o', kVariant = 'v', kArray = 'a', kStruct = 'r', kDictEntry = 'e';

struct Dbus {
    void* lib = nullptr;
    void (*error_init)(DBusError*) = nullptr;
    void (*error_free)(DBusError*) = nullptr;
    dbus_bool_t (*error_is_set)(const DBusError*) = nullptr;
    DBusConnection* (*bus_get_private)(DBusBusType, DBusError*) = nullptr;
    const char* (*bus_get_unique_name)(DBusConnection*) = nullptr;
    void (*connection_set_exit_on_disconnect)(DBusConnection*, dbus_bool_t) = nullptr;
    dbus_bool_t (*connection_register_object_path)(DBusConnection*, const char*, const DBusObjectPathVTable*, void*) = nullptr;
    dbus_bool_t (*connection_send)(DBusConnection*, DBusMessage*, uint32_t*) = nullptr;
    void (*connection_flush)(DBusConnection*) = nullptr;
    dbus_bool_t (*connection_read_write_dispatch)(DBusConnection*, int) = nullptr;
    void (*connection_close)(DBusConnection*) = nullptr;
    void (*connection_unref)(DBusConnection*) = nullptr;
    DBusMessage* (*message_new_method_call)(const char*, const char*, const char*, const char*) = nullptr;
    DBusMessage* (*message_new_method_return)(DBusMessage*) = nullptr;
    DBusMessage* (*message_new_error)(DBusMessage*, const char*, const char*) = nullptr;
    DBusMessage* (*message_new_signal)(const char*, const char*, const char*) = nullptr;
    void (*message_unref)(DBusMessage*) = nullptr;
    dbus_bool_t (*message_is_method_call)(DBusMessage*, const char*, const char*) = nullptr;
    dbus_bool_t (*message_get_args)(DBusMessage*, DBusError*, int, ...) = nullptr;
    void (*message_iter_init_append)(DBusMessage*, DBusMessageIter*) = nullptr;
    dbus_bool_t (*message_iter_append_basic)(DBusMessageIter*, int, const void*) = nullptr;
    dbus_bool_t (*message_iter_append_fixed_array)(DBusMessageIter*, int, const void*, int) = nullptr;
    dbus_bool_t (*message_iter_open_container)(DBusMessageIter*, int, const char*, DBusMessageIter*) = nullptr;
    dbus_bool_t (*message_iter_close_container)(DBusMessageIter*, DBusMessageIter*) = nullptr;

    bool load() {
        if (lib) return true;
        lib = dlopen("libdbus-1.so.3", RTLD_LAZY);
        if (!lib) return false;
        auto sym = [&](auto& fn, const char* name) {
            fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(dlsym(lib, name));
            return fn != nullptr;
        };
        if (sym(error_init, "dbus_error_init") && sym(error_free, "dbus_error_free") && sym(error_is_set, "dbus_error_is_set") &&
            sym(bus_get_private, "dbus_bus_get_private") && sym(bus_get_unique_name, "dbus_bus_get_unique_name") &&
            sym(connection_set_exit_on_disconnect, "dbus_connection_set_exit_on_disconnect") &&
            sym(connection_register_object_path, "dbus_connection_register_object_path") &&
            sym(connection_send, "dbus_connection_send") && sym(connection_flush, "dbus_connection_flush") &&
            sym(connection_read_write_dispatch, "dbus_connection_read_write_dispatch") &&
            sym(connection_close, "dbus_connection_close") && sym(connection_unref, "dbus_connection_unref") &&
            sym(message_new_method_call, "dbus_message_new_method_call") && sym(message_new_method_return, "dbus_message_new_method_return") &&
            sym(message_new_error, "dbus_message_new_error") && sym(message_new_signal, "dbus_message_new_signal") &&
            sym(message_unref, "dbus_message_unref") && sym(message_is_method_call, "dbus_message_is_method_call") &&
            sym(message_get_args, "dbus_message_get_args") && sym(message_iter_init_append, "dbus_message_iter_init_append") &&
            sym(message_iter_append_basic, "dbus_message_iter_append_basic") &&
            sym(message_iter_append_fixed_array, "dbus_message_iter_append_fixed_array") &&
            sym(message_iter_open_container, "dbus_message_iter_open_container") &&
            sym(message_iter_close_container, "dbus_message_iter_close_container"))
            return true;
        dlclose(lib), lib = nullptr;
        return false;
    }
} g_dbus;

constexpr const char* kSniIface = "org.kde.StatusNotifierItem";
constexpr const char* kSniPath = "/StatusNotifierItem";
constexpr const char* kMenuIface = "com.canonical.dbusmenu";
constexpr const char* kMenuPath = "/MenuBar";
constexpr const char* kIntrospectXml =
    "<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\" "
    "\"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">\n"
    "<node>\n"
    "  <interface name=\"org.kde.StatusNotifierItem\">\n"
    "    <property name=\"Category\" type=\"s\" access=\"read\"/>\n"
    "    <property name=\"Id\" type=\"s\" access=\"read\"/>\n"
    "    <property name=\"Title\" type=\"s\" access=\"read\"/>\n"
    "    <property name=\"Status\" type=\"s\" access=\"read\"/>\n"
    "    <property name=\"WindowId\" type=\"u\" access=\"read\"/>\n"
    "    <property name=\"ItemIsMenu\" type=\"b\" access=\"read\"/>\n"
    "    <property name=\"Menu\" type=\"o\" access=\"read\"/>\n"
    "    <property name=\"IconName\" type=\"s\" access=\"read\"/>\n"
    "    <property name=\"IconPixmap\" type=\"a(iiay)\" access=\"read\"/>\n"
    "    <property name=\"OverlayIconName\" type=\"s\" access=\"read\"/>\n"
    "    <property name=\"OverlayIconPixmap\" type=\"a(iiay)\" access=\"read\"/>\n"
    "    <property name=\"AttentionIconName\" type=\"s\" access=\"read\"/>\n"
    "    <property name=\"AttentionIconPixmap\" type=\"a(iiay)\" access=\"read\"/>\n"
    "    <property name=\"ToolTip\" type=\"(sa(iiay)ss)\" access=\"read\"/>\n"
    "    <method name=\"Activate\"><arg name=\"x\" type=\"i\" direction=\"in\"/><arg name=\"y\" type=\"i\" direction=\"in\"/></method>\n"
    "    <method name=\"SecondaryActivate\"><arg name=\"x\" type=\"i\" direction=\"in\"/><arg name=\"y\" type=\"i\" direction=\"in\"/></method>\n"
    "    <method name=\"XAyatanaSecondaryActivate\"><arg name=\"timestamp\" type=\"u\" direction=\"in\"/></method>\n"
    "    <method name=\"ProvideXdgActivationToken\"><arg name=\"token\" type=\"s\" direction=\"in\"/></method>\n"
    "    <method name=\"ContextMenu\"><arg name=\"x\" type=\"i\" direction=\"in\"/><arg name=\"y\" type=\"i\" direction=\"in\"/></method>\n"
    "    <method name=\"Scroll\"><arg name=\"delta\" type=\"i\" direction=\"in\"/><arg name=\"orientation\" type=\"s\" direction=\"in\"/></method>\n"
    "    <signal name=\"NewTitle\"/>\n"
    "    <signal name=\"NewIcon\"/>\n"
    "    <signal name=\"NewToolTip\"/>\n"
    "    <signal name=\"NewStatus\"><arg name=\"status\" type=\"s\"/></signal>\n"
    "  </interface>\n"
    "  <interface name=\"org.freedesktop.DBus.Properties\">\n"
    "    <method name=\"Get\"><arg name=\"iface\" type=\"s\" direction=\"in\"/><arg name=\"prop\" type=\"s\" direction=\"in\"/><arg name=\"val\" type=\"v\" direction=\"out\"/></method>\n"
    "    <method name=\"GetAll\"><arg name=\"iface\" type=\"s\" direction=\"in\"/><arg name=\"props\" type=\"a{sv}\" direction=\"out\"/></method>\n"
    "  </interface>\n"
    "  <interface name=\"org.freedesktop.DBus.Introspectable\">\n"
    "    <method name=\"Introspect\"><arg name=\"xml\" type=\"s\" direction=\"out\"/></method>\n"
    "  </interface>\n"
    "</node>\n";
constexpr const char* kMenuIntrospectXml =
    "<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\" "
    "\"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">\n"
    "<node>\n"
    "  <interface name=\"com.canonical.dbusmenu\">\n"
    "    <property name=\"Version\" type=\"u\" access=\"read\"/>\n"
    "    <property name=\"Status\" type=\"s\" access=\"read\"/>\n"
    "    <method name=\"GetLayout\"><arg name=\"parentId\" type=\"i\" direction=\"in\"/><arg name=\"recursionDepth\" type=\"i\" direction=\"in\"/><arg name=\"propertyNames\" type=\"as\" direction=\"in\"/><arg name=\"revision\" type=\"u\" direction=\"out\"/><arg name=\"layout\" type=\"(ia{sv}av)\" direction=\"out\"/></method>\n"
    "    <method name=\"AboutToShow\"><arg name=\"id\" type=\"i\" direction=\"in\"/><arg name=\"needUpdate\" type=\"b\" direction=\"out\"/></method>\n"
    "    <method name=\"Event\"><arg name=\"id\" type=\"i\" direction=\"in\"/><arg name=\"eventId\" type=\"s\" direction=\"in\"/><arg name=\"data\" type=\"v\" direction=\"in\"/><arg name=\"timestamp\" type=\"u\" direction=\"in\"/></method>\n"
    "  </interface>\n"
    "  <interface name=\"org.freedesktop.DBus.Properties\">\n"
    "    <method name=\"Get\"><arg name=\"iface\" type=\"s\" direction=\"in\"/><arg name=\"prop\" type=\"s\" direction=\"in\"/><arg name=\"val\" type=\"v\" direction=\"out\"/></method>\n"
    "    <method name=\"GetAll\"><arg name=\"iface\" type=\"s\" direction=\"in\"/><arg name=\"props\" type=\"a{sv}\" direction=\"out\"/></method>\n"
    "  </interface>\n"
    "  <interface name=\"org.freedesktop.DBus.Introspectable\">\n"
    "    <method name=\"Introspect\"><arg name=\"xml\" type=\"s\" direction=\"out\"/></method>\n"
    "  </interface>\n"
    "</node>\n";

struct Item {
    uint64_t hwnd = 0;
    uint32_t id = 0;
    int size = 0;
    std::vector<uint8_t> pixmap;  // ARGB32 network byte order (big-endian)
    std::string tip, sni_id;
    DBusConnection* conn = nullptr;
};

struct Command {
    bool remove = false;
    uint64_t hwnd = 0;
    uint32_t id = 0;
    int size = 0;
    std::vector<uint32_t> argb;
    std::string tip;
};

std::mutex g_mu;
std::deque<Command> g_queue;
std::atomic<bool> g_stop{false};
std::thread& g_thread = *new std::thread;  // not destroyed: the program may end while it runs, as when the screen goes away
Callback g_cb;

void append_pixmap(DBusMessageIter* parent, int size, const std::vector<uint8_t>& bytes) {
    DBusMessageIter arr;
    g_dbus.message_iter_open_container(parent, kArray, "(iiay)", &arr);
    if (size > 0 && bytes.size() == static_cast<size_t>(size) * static_cast<size_t>(size) * 4) {
        DBusMessageIter st, ay;
        g_dbus.message_iter_open_container(&arr, kStruct, nullptr, &st);
        const int32_t w = size, h = size;
        g_dbus.message_iter_append_basic(&st, kInt32, &w);
        g_dbus.message_iter_append_basic(&st, kInt32, &h);
        g_dbus.message_iter_open_container(&st, kArray, "y", &ay);
        const uint8_t* ptr = bytes.data();
        g_dbus.message_iter_append_fixed_array(&ay, kByte, &ptr, static_cast<int>(bytes.size()));
        g_dbus.message_iter_close_container(&st, &ay);
        g_dbus.message_iter_close_container(&arr, &st);
    }
    g_dbus.message_iter_close_container(parent, &arr);
}

bool append_prop(DBusMessageIter* parent, const Item& it, const char* name) {
    DBusMessageIter var;
    auto str = [&](const char* v) {
        g_dbus.message_iter_open_container(parent, kVariant, "s", &var);
        g_dbus.message_iter_append_basic(&var, kString, &v);
        g_dbus.message_iter_close_container(parent, &var);
    };
    const char* title = it.tip.empty() ? "Windows" : it.tip.c_str();
    if (!std::strcmp(name, "Category")) return str("ApplicationStatus"), true;
    if (!std::strcmp(name, "Id")) return str(it.sni_id.c_str()), true;
    if (!std::strcmp(name, "Title")) return str(title), true;
    if (!std::strcmp(name, "Status")) return str("Active"), true;
    if (!std::strcmp(name, "IconName") || !std::strcmp(name, "OverlayIconName") || !std::strcmp(name, "AttentionIconName")) return str(""), true;
    if (!std::strcmp(name, "WindowId")) {
        const uint32_t zero = 0;
        g_dbus.message_iter_open_container(parent, kVariant, "u", &var);
        g_dbus.message_iter_append_basic(&var, kUint32, &zero);
        g_dbus.message_iter_close_container(parent, &var);
        return true;
    }
    if (!std::strcmp(name, "ItemIsMenu")) {
        const dbus_bool_t no = 0;
        g_dbus.message_iter_open_container(parent, kVariant, "b", &var);
        g_dbus.message_iter_append_basic(&var, kBool, &no);
        g_dbus.message_iter_close_container(parent, &var);
        return true;
    }
    if (!std::strcmp(name, "Menu")) {
        g_dbus.message_iter_open_container(parent, kVariant, "o", &var);
        g_dbus.message_iter_append_basic(&var, kObjPath, &kMenuPath);
        g_dbus.message_iter_close_container(parent, &var);
        return true;
    }
    if (!std::strcmp(name, "IconPixmap")) {
        g_dbus.message_iter_open_container(parent, kVariant, "a(iiay)", &var);
        append_pixmap(&var, it.size, it.pixmap);
        g_dbus.message_iter_close_container(parent, &var);
        return true;
    }
    if (!std::strcmp(name, "OverlayIconPixmap") || !std::strcmp(name, "AttentionIconPixmap")) {
        g_dbus.message_iter_open_container(parent, kVariant, "a(iiay)", &var);
        append_pixmap(&var, 0, {});
        g_dbus.message_iter_close_container(parent, &var);
        return true;
    }
    if (!std::strcmp(name, "ToolTip")) {
        DBusMessageIter st;
        const char* empty = "";
        g_dbus.message_iter_open_container(parent, kVariant, "(sa(iiay)ss)", &var);
        g_dbus.message_iter_open_container(&var, kStruct, nullptr, &st);
        g_dbus.message_iter_append_basic(&st, kString, &empty);
        append_pixmap(&st, 0, {});
        g_dbus.message_iter_append_basic(&st, kString, &title);
        g_dbus.message_iter_append_basic(&st, kString, &empty);
        g_dbus.message_iter_close_container(&var, &st);
        g_dbus.message_iter_close_container(parent, &var);
        return true;
    }
    return false;
}

DBusHandlerResult on_message(DBusConnection* conn, DBusMessage* msg, void* data) {
    const auto* it = static_cast<const Item*>(data);
    DBusMessage* reply = nullptr;
    if (g_dbus.message_is_method_call(msg, "org.freedesktop.DBus.Introspectable", "Introspect")) {
        reply = g_dbus.message_new_method_return(msg);
        DBusMessageIter iter;
        g_dbus.message_iter_init_append(reply, &iter);
        g_dbus.message_iter_append_basic(&iter, kString, &kIntrospectXml);
    } else if (g_dbus.message_is_method_call(msg, "org.freedesktop.DBus.Properties", "Get")) {
        DBusError err{};
        g_dbus.error_init(&err);
        const char *iface = nullptr, *prop = nullptr;
        if (g_dbus.message_get_args(msg, &err, kString, &iface, kString, &prop, 0) && iface && prop && !std::strcmp(iface, kSniIface)) {
            reply = g_dbus.message_new_method_return(msg);
            DBusMessageIter iter;
            g_dbus.message_iter_init_append(reply, &iter);
            if (!append_prop(&iter, *it, prop)) {
                g_dbus.message_unref(reply);
                reply = g_dbus.message_new_error(msg, "org.freedesktop.DBus.Error.UnknownProperty", prop);
            }
        } else {
            reply = g_dbus.message_new_error(msg, "org.freedesktop.DBus.Error.InvalidArgs", "invalid property");
        }
        g_dbus.error_free(&err);
    } else if (g_dbus.message_is_method_call(msg, "org.freedesktop.DBus.Properties", "GetAll")) {
        reply = g_dbus.message_new_method_return(msg);
        DBusMessageIter iter, dict;
        g_dbus.message_iter_init_append(reply, &iter);
        g_dbus.message_iter_open_container(&iter, kArray, "{sv}", &dict);
        for (const char* p : {"Category", "Id", "Title", "Status", "WindowId", "ItemIsMenu", "Menu", "IconName", "IconPixmap",
                              "OverlayIconName", "OverlayIconPixmap", "AttentionIconName", "AttentionIconPixmap", "ToolTip"}) {
            DBusMessageIter ent;
            g_dbus.message_iter_open_container(&dict, kDictEntry, nullptr, &ent);
            g_dbus.message_iter_append_basic(&ent, kString, &p);
            append_prop(&ent, *it, p);
            g_dbus.message_iter_close_container(&dict, &ent);
        }
        g_dbus.message_iter_close_container(&iter, &dict);
    } else if (g_dbus.message_is_method_call(msg, kSniIface, "ProvideXdgActivationToken")) {
        DBusError err{};
        g_dbus.error_init(&err);
        const char* tok = nullptr;
        if (g_dbus.message_get_args(msg, &err, kString, &tok, 0) && tok && *tok) setenv("XDG_ACTIVATION_TOKEN", tok, 1);
        g_dbus.error_free(&err);
        reply = g_dbus.message_new_method_return(msg);
    } else if (g_dbus.message_is_method_call(msg, kSniIface, "Activate")) {
        if (g_cb) g_cb(it->hwnd, it->id, 0);
        reply = g_dbus.message_new_method_return(msg);
    } else if (g_dbus.message_is_method_call(msg, kSniIface, "ContextMenu") ||
               g_dbus.message_is_method_call(msg, kSniIface, "SecondaryActivate") ||
               g_dbus.message_is_method_call(msg, kSniIface, "XAyatanaSecondaryActivate")) {
        if (g_cb) g_cb(it->hwnd, it->id, 1);
        reply = g_dbus.message_new_method_return(msg);
    } else if (g_dbus.message_is_method_call(msg, kSniIface, "Scroll")) {
        reply = g_dbus.message_new_method_return(msg);
    } else {
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }
    if (reply) g_dbus.connection_send(conn, reply, nullptr), g_dbus.connection_flush(conn), g_dbus.message_unref(reply);
    return DBUS_HANDLER_RESULT_HANDLED;
}

void append_menu_item(DBusMessageIter* arr, int32_t id, const char* label) {
    DBusMessageIter var, st, props, ent, v, kids;
    g_dbus.message_iter_open_container(arr, kVariant, "(ia{sv}av)", &var);
    g_dbus.message_iter_open_container(&var, kStruct, nullptr, &st);
    g_dbus.message_iter_append_basic(&st, kInt32, &id);
    g_dbus.message_iter_open_container(&st, kArray, "{sv}", &props);
    const char* key = "label";
    g_dbus.message_iter_open_container(&props, kDictEntry, nullptr, &ent);
    g_dbus.message_iter_append_basic(&ent, kString, &key);
    g_dbus.message_iter_open_container(&ent, kVariant, "s", &v);
    g_dbus.message_iter_append_basic(&v, kString, &label);
    g_dbus.message_iter_close_container(&ent, &v);
    g_dbus.message_iter_close_container(&props, &ent);
    g_dbus.message_iter_close_container(&st, &props);
    g_dbus.message_iter_open_container(&st, kArray, "v", &kids);
    g_dbus.message_iter_close_container(&st, &kids);
    g_dbus.message_iter_close_container(&var, &st);
    g_dbus.message_iter_close_container(arr, &var);
}

DBusHandlerResult on_menu_message(DBusConnection* conn, DBusMessage* msg, void* data) {
    const auto* it = static_cast<const Item*>(data);
    DBusMessage* reply = nullptr;
    if (g_dbus.message_is_method_call(msg, "org.freedesktop.DBus.Introspectable", "Introspect")) {
        reply = g_dbus.message_new_method_return(msg);
        DBusMessageIter iter;
        g_dbus.message_iter_init_append(reply, &iter);
        g_dbus.message_iter_append_basic(&iter, kString, &kMenuIntrospectXml);
    } else if (g_dbus.message_is_method_call(msg, "org.freedesktop.DBus.Properties", "GetAll")) {
        reply = g_dbus.message_new_method_return(msg);
        DBusMessageIter iter, dict, ent, var;
        g_dbus.message_iter_init_append(reply, &iter);
        g_dbus.message_iter_open_container(&iter, kArray, "{sv}", &dict);
        const char *k1 = "Version", *k2 = "Status", *v2 = "normal";
        const uint32_t v1 = 3;
        g_dbus.message_iter_open_container(&dict, kDictEntry, nullptr, &ent);
        g_dbus.message_iter_append_basic(&ent, kString, &k1);
        g_dbus.message_iter_open_container(&ent, kVariant, "u", &var);
        g_dbus.message_iter_append_basic(&var, kUint32, &v1);
        g_dbus.message_iter_close_container(&ent, &var);
        g_dbus.message_iter_close_container(&dict, &ent);
        g_dbus.message_iter_open_container(&dict, kDictEntry, nullptr, &ent);
        g_dbus.message_iter_append_basic(&ent, kString, &k2);
        g_dbus.message_iter_open_container(&ent, kVariant, "s", &var);
        g_dbus.message_iter_append_basic(&var, kString, &v2);
        g_dbus.message_iter_close_container(&ent, &var);
        g_dbus.message_iter_close_container(&dict, &ent);
        g_dbus.message_iter_close_container(&iter, &dict);
    } else if (g_dbus.message_is_method_call(msg, kMenuIface, "GetLayout")) {
        reply = g_dbus.message_new_method_return(msg);
        DBusMessageIter iter, st, props, kids;
        const uint32_t rev = 1;
        const int32_t root = 0;
        g_dbus.message_iter_init_append(reply, &iter);
        g_dbus.message_iter_append_basic(&iter, kUint32, &rev);
        g_dbus.message_iter_open_container(&iter, kStruct, nullptr, &st);
        g_dbus.message_iter_append_basic(&st, kInt32, &root);
        g_dbus.message_iter_open_container(&st, kArray, "{sv}", &props);
        g_dbus.message_iter_close_container(&st, &props);
        g_dbus.message_iter_open_container(&st, kArray, "v", &kids);
        append_menu_item(&kids, 1, it->tip.empty() ? "Open" : it->tip.c_str());
        append_menu_item(&kids, 2, "Menu");
        g_dbus.message_iter_close_container(&st, &kids);
        g_dbus.message_iter_close_container(&iter, &st);
    } else if (g_dbus.message_is_method_call(msg, kMenuIface, "AboutToShow")) {
        reply = g_dbus.message_new_method_return(msg);
        DBusMessageIter iter;
        const dbus_bool_t no = 0;
        g_dbus.message_iter_init_append(reply, &iter);
        g_dbus.message_iter_append_basic(&iter, kBool, &no);
    } else if (g_dbus.message_is_method_call(msg, kMenuIface, "Event")) {
        DBusError err{};
        g_dbus.error_init(&err);
        int32_t id = 0;
        const char* ev = nullptr;
        if (g_dbus.message_get_args(msg, &err, kInt32, &id, kString, &ev, 0) && ev && !std::strcmp(ev, "clicked") && g_cb) {
            g_cb(it->hwnd, it->id, id == 2 ? 1 : 0);
        }
        g_dbus.error_free(&err);
        reply = g_dbus.message_new_method_return(msg);
    } else {
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }
    if (reply) g_dbus.connection_send(conn, reply, nullptr), g_dbus.connection_flush(conn), g_dbus.message_unref(reply);
    return DBUS_HANDLER_RESULT_HANDLED;
}

void emit_signal(DBusConnection* conn, const char* name) {
    if (DBusMessage* sig = g_dbus.message_new_signal(kSniPath, kSniIface, name)) {
        g_dbus.connection_send(conn, sig, nullptr);
        g_dbus.message_unref(sig);
    }
}

void register_watcher(DBusConnection* conn) {
    const char* unique = g_dbus.bus_get_unique_name(conn);
    if (!unique) return;
    if (DBusMessage* call = g_dbus.message_new_method_call("org.kde.StatusNotifierWatcher", "/StatusNotifierWatcher",
                                                           "org.kde.StatusNotifierWatcher", "RegisterStatusNotifierItem")) {
        DBusMessageIter iter;
        g_dbus.message_iter_init_append(call, &iter);
        g_dbus.message_iter_append_basic(&iter, kString, &unique);
        g_dbus.connection_send(conn, call, nullptr);
        g_dbus.connection_flush(conn);
        g_dbus.message_unref(call);
    }
}

std::vector<uint8_t> to_big_endian(const std::vector<uint32_t>& argb) {
    std::vector<uint8_t> out(argb.size() * 4);
    for (size_t i = 0; i < argb.size(); ++i) {
        const uint32_t v = argb[i];
        out[i * 4 + 0] = static_cast<uint8_t>(v >> 24);
        out[i * 4 + 1] = static_cast<uint8_t>(v >> 16);
        out[i * 4 + 2] = static_cast<uint8_t>(v >> 8);
        out[i * 4 + 3] = static_cast<uint8_t>(v);
    }
    return out;
}

void run() {
    std::map<std::pair<uint64_t, uint32_t>, std::unique_ptr<Item>> items;
    static const DBusObjectPathVTable kVTable{nullptr, on_message, {}};
    static const DBusObjectPathVTable kMenuVTable{nullptr, on_menu_message, {}};
    while (!g_stop.load()) {
        std::deque<Command> batch;
        {
            std::lock_guard lk(g_mu);
            batch.swap(g_queue);
        }
        for (auto& cmd : batch) {
            const std::pair<uint64_t, uint32_t> key{cmd.hwnd, cmd.id};
            if (cmd.remove) {
                if (auto it = items.find(key); it != items.end()) {
                    if (it->second->conn) g_dbus.connection_close(it->second->conn), g_dbus.connection_unref(it->second->conn);
                    items.erase(it);
                }
                continue;
            }
            auto it = items.find(key);
            if (it == items.end()) {
                DBusError err{};
                g_dbus.error_init(&err);
                DBusConnection* conn = g_dbus.bus_get_private(DBUS_BUS_SESSION, &err);
                const bool failed = !conn || g_dbus.error_is_set(&err);
                g_dbus.error_free(&err);
                if (failed) {
                    if (conn) g_dbus.connection_close(conn), g_dbus.connection_unref(conn);
                    continue;
                }
                g_dbus.connection_set_exit_on_disconnect(conn, 0);
                auto item = std::make_unique<Item>();
                item->hwnd = cmd.hwnd, item->id = cmd.id, item->size = cmd.size;
                item->pixmap = to_big_endian(cmd.argb), item->tip = std::move(cmd.tip);
                item->sni_id = "pocketnt-" + std::to_string(cmd.hwnd) + "-" + std::to_string(cmd.id);
                item->conn = conn;
                g_dbus.connection_register_object_path(conn, kSniPath, &kVTable, item.get());
                g_dbus.connection_register_object_path(conn, kMenuPath, &kMenuVTable, item.get());
                register_watcher(conn);
                items.emplace(key, std::move(item));
            } else {
                Item& item = *it->second;
                if (cmd.size > 0 && !cmd.argb.empty()) item.size = cmd.size, item.pixmap = to_big_endian(cmd.argb);
                item.tip = std::move(cmd.tip);
                emit_signal(item.conn, "NewIcon");
                emit_signal(item.conn, "NewTitle");
                emit_signal(item.conn, "NewToolTip");
                g_dbus.connection_flush(item.conn);
            }
        }
        if (items.empty()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }
        const int wait = items.size() == 1 ? 50 : 10;
        for (auto& [k, item] : items) g_dbus.connection_read_write_dispatch(item->conn, wait);
    }
    for (auto& [k, item] : items)
        if (item->conn) g_dbus.connection_close(item->conn), g_dbus.connection_unref(item->conn);
}

}  // namespace

void start(Callback on_click) {
    if (g_thread.joinable() || !g_dbus.load()) return;
    g_cb = std::move(on_click);
    g_stop.store(false);
    g_thread = std::thread(run);
}

void update(uint64_t hwnd, uint32_t id, int size, std::vector<uint32_t> argb, std::string tip) {
    if (!g_thread.joinable()) return;
    std::lock_guard lk(g_mu);
    g_queue.push_back({false, hwnd, id, size, std::move(argb), std::move(tip)});
}

void remove(uint64_t hwnd, uint32_t id) {
    if (!g_thread.joinable()) return;
    std::lock_guard lk(g_mu);
    g_queue.push_back({true, hwnd, id, 0, {}, {}});
}

void stop() {
    if (!g_thread.joinable()) return;
    g_stop.store(true);
    g_thread.join();
    std::lock_guard lk(g_mu);
    g_queue.clear();
    g_cb = nullptr;
}

}  // namespace tray
