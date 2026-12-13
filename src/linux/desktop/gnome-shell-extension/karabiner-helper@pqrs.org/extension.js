import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Clutter from 'gi://Clutter';
import {Extension} from 'resource:///org/gnome/shell/extensions/extension.js';

const DBUS_IFACE = `
<node>
  <interface name="org.pqrs.Karabiner.GnomeHelper">
    <method name="GetActiveWindow">
      <arg type="s" direction="out" name="json"/>
    </method>
    <method name="ListWindows">
      <arg type="s" direction="out" name="json"/>
    </method>
    <method name="ActivateWindow">
      <arg type="i" direction="in" name="pid"/>
      <arg type="b" direction="out" name="ok"/>
    </method>
    <method name="MovePointer">
      <arg type="i" direction="in" name="x"/>
      <arg type="i" direction="in" name="y"/>
      <arg type="b" direction="out" name="ok"/>
    </method>
    <signal name="ActiveWindowChanged">
      <arg type="s" name="json"/>
    </signal>
  </interface>
</node>`;

export default class KarabinerHelperExtension extends Extension {
    enable() {
        this._dbusImpl = Gio.DBusExportedObject.wrapJSObject(DBUS_IFACE, this);
        this._dbusImpl.export(Gio.DBus.session, '/org/pqrs/Karabiner/GnomeHelper');

        this._focusSignalId = global.display.connect('notify::focus-window', () => {
            try {
                this._dbusImpl.emit_signal(
                    'ActiveWindowChanged',
                    new GLib.Variant('(s)', [this.GetActiveWindow()])
                );
            } catch (_e) {
                // Ignore transient signal errors during shell shutdown
            }
        });
    }

    disable() {
        if (this._focusSignalId) {
            global.display.disconnect(this._focusSignalId);
            this._focusSignalId = null;
        }
        if (this._dbusImpl) {
            this._dbusImpl.unexport();
            this._dbusImpl = null;
        }
    }

    GetActiveWindow() {
        const win = global.display.focus_window;
        if (!win) {
            return '{}';
        }
        const rect = win.get_frame_rect();
        return JSON.stringify({
            wm_class: win.get_wm_class() || '',
            wm_class_instance: win.get_wm_class_instance() || '',
            title: win.get_title() || '',
            pid: win.get_pid() || 0,
            x: rect.x,
            y: rect.y,
            width: rect.width,
            height: rect.height,
        });
    }

    ListWindows() {
        const result = [];
        for (const actor of global.get_window_actors()) {
            const win = actor.meta_window;
            if (!win || win.is_skip_taskbar()) {
                continue;
            }
            result.push({
                wm_class: win.get_wm_class() || '',
                wm_class_instance: win.get_wm_class_instance() || '',
                title: win.get_title() || '',
                pid: win.get_pid() || 0,
            });
        }
        return JSON.stringify(result);
    }

    ActivateWindow(pid) {
        const actors = global.get_window_actors();
        for (const actor of actors) {
            const win = actor.meta_window;
            if (win && win.get_pid() === pid) {
                win.activate(global.get_current_time());
                return true;
            }
        }
        return false;
    }

    MovePointer(x, y) {
        try {
            const seat = Clutter.get_default_backend().get_default_seat();
            seat.warp_pointer(x, y);
            return true;
        } catch (_e) {
            return false;
        }
    }
}
