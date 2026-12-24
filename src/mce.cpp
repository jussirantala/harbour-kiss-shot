#include "mce.h"

#include <cstdio>
#include <initializer_list>
#include <cstring>

#ifdef KS_HAVE_DBUS
#include <dbus/dbus.h>
#endif

namespace ks {

#ifdef KS_HAVE_DBUS

namespace {
constexpr const char *kService = "com.nokia.mce";
constexpr const char *kRequestPath = "/com/nokia/mce/request";
constexpr const char *kRequestIface = "com.nokia.mce.request";
constexpr const char *kSignalIface = "com.nokia.mce.signal";

// MCE reports "locked", "locked-dim", "locked-delay", "silent-locked" ...: all but "unlocked" count.
bool isLocked(const char *mode) { return std::strcmp(mode, "unlocked") != 0; }
}

struct MceWatch::Impl {
	DBusConnection *conn = nullptr;
};

bool MceWatch::init()
{
	if (impl_) return true;
	DBusError err;
	dbus_error_init(&err);
	DBusConnection *conn = dbus_bus_get_private(DBUS_BUS_SYSTEM, &err);
	if (!conn) {
		std::fprintf(stderr, "[kiss-shot] no system bus: %s\n", err.message ? err.message : "?");
		dbus_error_free(&err);
		return false;
	}
	dbus_connection_set_exit_on_disconnect(conn, FALSE);
	impl_ = new Impl{conn};

	dbus_bus_add_match(conn,
	                   "type='signal',interface='com.nokia.mce.signal',member='display_status_ind'", &err);
	dbus_error_free(&err);
	dbus_bus_add_match(conn, "type='signal',interface='com.nokia.mce.signal',member='tklock_mode_ind'", &err);
	dbus_error_free(&err);
	dbus_connection_flush(conn);

	// The state now; the signals only report changes.
	for (const char *method : {"get_display_status", "get_tklock_mode"}) {
		DBusMessage *call = dbus_message_new_method_call(kService, kRequestPath, kRequestIface, method);
		if (!call) continue;
		DBusMessage *reply = dbus_connection_send_with_reply_and_block(conn, call, 500, &err);
		dbus_message_unref(call);
		const char *value = nullptr;
		if (reply && dbus_message_get_args(reply, &err, DBUS_TYPE_STRING, &value, DBUS_TYPE_INVALID) && value) {
			if (std::strcmp(method, "get_display_status") == 0)
				displayOff_ = std::strcmp(value, "off") == 0;
			else
				locked_ = isLocked(value);
		} else {
			std::fprintf(stderr, "[kiss-shot] MCE %s failed: %s\n", method, err.message ? err.message : "?");
		}
		if (reply) dbus_message_unref(reply);
		dbus_error_free(&err);
	}
	std::fprintf(stderr, "[kiss-shot] MCE: display %s, touch %s\n", displayOff_ ? "off" : "on",
	             locked_ ? "locked" : "unlocked");
	return true;
}

void MceWatch::poll()
{
	if (!impl_ || !impl_->conn) return;
	DBusConnection *conn = impl_->conn;
	if (!dbus_connection_read_write(conn, 0) && !dbus_connection_get_is_connected(conn)) {
		std::fprintf(stderr, "[kiss-shot] system bus connection lost\n");
		dbus_connection_close(conn);
		dbus_connection_unref(conn);
		impl_->conn = nullptr;
		displayOff_ = locked_ = false;
		return;
	}
	while (DBusMessage *msg = dbus_connection_pop_message(conn)) {
		const char *value = nullptr;
		if (dbus_message_is_signal(msg, kSignalIface, "display_status_ind") &&
		    dbus_message_get_args(msg, nullptr, DBUS_TYPE_STRING, &value, DBUS_TYPE_INVALID) && value) {
			displayOff_ = std::strcmp(value, "off") == 0;
			std::fprintf(stderr, "[kiss-shot] MCE display %s\n", value);
		} else if (dbus_message_is_signal(msg, kSignalIface, "tklock_mode_ind") &&
		           dbus_message_get_args(msg, nullptr, DBUS_TYPE_STRING, &value, DBUS_TYPE_INVALID) && value) {
			locked_ = isLocked(value);
			std::fprintf(stderr, "[kiss-shot] MCE touch lock %s\n", value);
		}
		dbus_message_unref(msg);
	}
}

MceWatch::~MceWatch()
{
	if (!impl_) return;
	if (impl_->conn) {
		dbus_connection_close(impl_->conn);
		dbus_connection_unref(impl_->conn);
	}
	delete impl_;
}

#else

struct MceWatch::Impl {};
bool MceWatch::init() { return false; }
void MceWatch::poll() {}
MceWatch::~MceWatch() {}

#endif

} // namespace ks
