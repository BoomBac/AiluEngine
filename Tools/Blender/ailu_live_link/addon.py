import bpy
import traceback
import time

from . import analysis, connection, dirty_tracker, identity, material_bake, object_sync, protocol


class AILU_OT_connect(bpy.types.Operator):
    bl_idname = "ailu_live_link.connect"
    bl_label = "Connect to Ailu"

    def execute(self, context):
        connection.connection.connect(context.scene.ailu_live_link_host,
            context.scene.ailu_live_link_port, context.scene.ailu_live_link_auto_reconnect)
        return {"FINISHED"}


class AILU_OT_disconnect(bpy.types.Operator):
    bl_idname = "ailu_live_link.disconnect"
    bl_label = "Disconnect"

    def execute(self, context):
        connection.connection.disconnect()
        return {"FINISHED"}


class AILU_OT_full_sync(bpy.types.Operator):
    bl_idname = "ailu_live_link.full_sync"
    bl_label = "Full Sync"

    def execute(self, context):
        try:
            _FullSync(context, connection.connection)
        except Exception as error:
            traceback.print_exc()
            self.report({"ERROR"}, f"Full Sync failed: {error}")
            return {"CANCELLED"}
        return {"FINISHED"}


class AILU_OT_preview_sync(bpy.types.Operator):
    bl_idname = "ailu_live_link.preview_sync"
    bl_label = "Preview Sync"

    def execute(self, context):
        try:
            _FullSync(context, connection.connection, mode="preview")
        except Exception as error:
            traceback.print_exc()
            self.report({"ERROR"}, f"Preview Sync failed: {error}")
            return {"CANCELLED"}
        return {"FINISHED"}


class AILU_PT_panel(bpy.types.Panel):
    bl_label = "Ailu Live Link"
    bl_idname = "AILU_PT_live_link"
    bl_space_type = "VIEW_3D"
    bl_region_type = "UI"
    bl_category = "Ailu"

    def draw(self, context):
        layout = self.layout
        scene = context.scene
        link = connection.connection
        link.poll()
        layout.prop(scene, "ailu_live_link_host")
        layout.prop(scene, "ailu_live_link_port")
        layout.prop(scene, "ailu_live_link_auto_reconnect")
        row = layout.row(align=True)
        row.operator("ailu_live_link.disconnect" if link.connected else "ailu_live_link.connect")
        layout.operator("ailu_live_link.full_sync")
        row = layout.row()
        row.enabled = link.control_supported and link.sync_modes_supported
        row.operator("ailu_live_link.preview_sync")
        layout.label(text=link.status)
        if link.last_error:
            layout.label(text=link.last_error, icon="ERROR")
        layout.label(text=f"Queued: {link.queued_bytes} bytes")


_classes = (AILU_OT_connect, AILU_OT_disconnect, AILU_OT_full_sync, AILU_OT_preview_sync, AILU_PT_panel)
_timer_running = False
_was_connected = False
_synced_scene_guid = ""
_synced_scene_pointer = 0
_authorized_epoch = -1
_observed_scene_pointer = 0
_observed_epoch = -1
_loaded_scene = False


def _ScenePointer(scene):
    return scene.as_pointer() if scene is not None else 0


def _InvalidateSync():
    global _synced_scene_guid, _synced_scene_pointer, _authorized_epoch
    _synced_scene_guid = ""
    _synced_scene_pointer = 0
    _authorized_epoch = -1


def _ControlResult(link, request_id, action, status, message="", epoch=None):
    if (request_id and link.connected and link.control_supported
            and (epoch is None or link.connection_epoch == epoch)):
        value = {"request_id": request_id, "action": action, "status": status}
        if message:
            value["message"] = str(message).encode("utf-8")[:4096].decode("utf-8", errors="ignore")
        link.send_json(protocol.CONTROL_RESULT, value)


def _Drain(link, context, epoch, scene_pointer):
    progress, deadline = None, time.monotonic() + 60.0
    while True:
        if (not link.connected or link.connection_epoch != epoch
                or _ScenePointer(context.scene) != scene_pointer):
            raise ConnectionError("Full Sync connection or scene changed before its End drained")
        current = (link.queued_bytes, link._wire_offset)
        if not link.queued_bytes and link._wire_packet is None:
            return
        if current != progress:
            progress, deadline = current, time.monotonic() + 60.0
        if time.monotonic() >= deadline:
            raise TimeoutError("Full Sync send queue made no progress for 60 seconds")
        link.poll()
        time.sleep(.001)


def _FullSync(context, link, request_id="", mode="full"):
    global _was_connected, _synced_scene_guid, _synced_scene_pointer, _authorized_epoch
    global _observed_scene_pointer, _observed_epoch
    if mode not in {"full", "preview"}:
        raise ValueError("Invalid sync mode; expected preview or full")
    if mode == "preview" and not (link.control_supported and link.sync_modes_supported):
        raise RuntimeError("Preview requires negotiated manual_control_v1 and sync_modes_v1")
    if mode == "preview" and not (getattr(link, "scalar_channels_supported", False) and
                                  getattr(link, "preview_emission_supported", False) and link.uv_transforms_supported):
        raise RuntimeError("Preview material support differs between Engine and Blender. Update both before syncing.")
    if link.control_busy:
        raise RuntimeError("Blender is busy with another analysis or sync")
    if not link.connected or context.scene is None:
        raise ConnectionError("Connect to Ailu with an active scene first")
    if dirty_tracker.is_transforming(context):
        raise RuntimeError("Finish the active transform before Full Sync")
    _InvalidateSync()
    epoch, scene_pointer = link.connection_epoch, _ScenePointer(context.scene)
    previous_request, previous_mode = link.control_request_id, link.sync_mode
    link.sync_mode = mode
    link.control_busy = True
    link.control_request_id = request_id
    try:
        _ControlResult(link, request_id, "sync", "started", epoch=epoch)
        object_sync.full_sync(context, link)
        _Drain(link, context, epoch, scene_pointer)
        with material_bake.ExportPolicy(mode, link.uv_transforms_supported):
            dirty_tracker.mark_synced(context.scene)
        _synced_scene_guid = identity.get_session_guid(context.scene)
        _synced_scene_pointer = _observed_scene_pointer = scene_pointer
        _authorized_epoch = _observed_epoch = epoch
        _was_connected = True
        # Sender completion only: the Editor waits for its own successfully applied End.
        _ControlResult(link, request_id, "sync", "export_complete", epoch=epoch)
    except Exception:
        _InvalidateSync()
        link.sync_mode = previous_mode if link.connection_epoch == epoch else "full"
        raise
    finally:
        link.control_request_id = previous_request if link.connection_epoch == epoch else ""
        link.control_busy = False


def _ExecuteControl(context, link, request):
    request_id, action, epoch = request["request_id"], request["action"], request["epoch"]
    if epoch != link.connection_epoch:
        return
    try:
        if request.get("error"):
            raise RuntimeError(request["error"])
        if context.scene is None:
            raise RuntimeError("No active Blender scene")
        if dirty_tracker.is_transforming(context):
            raise RuntimeError("Finish the active transform before analysis or sync")
        if action == "sync":
            _FullSync(context, link, request_id, request.get("mode", "full"))
        else:
            if link.control_busy:
                raise RuntimeError("Blender is busy with another analysis or sync")
            link.control_busy = True
            try:
                _ControlResult(link, request_id, action, "started", epoch=epoch)
                analysis.Analyze(context, link, request_id)
            finally:
                link.control_busy = False
    except Exception as error:
        traceback.print_exc()
        _ControlResult(link, request_id, action, "failed", str(error), epoch)


@bpy.app.handlers.persistent
def _on_load(_unused):
    global _was_connected, _loaded_scene
    _InvalidateSync()
    _was_connected = False
    _loaded_scene = True


def _timer():
    global _was_connected, _observed_scene_pointer, _observed_epoch, _loaded_scene
    link = connection.connection
    link.poll()
    # poll/send and panel redraw can run inside a long bpy operator. They only enqueue controls.
    if link.control_busy:
        return 0.05
    context = bpy.context
    try:
        scene_pointer = _ScenePointer(context.scene)
        scene_changed = _loaded_scene or (_observed_scene_pointer != 0 and scene_pointer != _observed_scene_pointer)
        if scene_changed:
            _InvalidateSync()
            _loaded_scene = False
            if link._running:
                link.reset_scene_connection()
            _observed_scene_pointer, _observed_epoch = scene_pointer, link.connection_epoch
            _was_connected = False
            return 0.05
        if not link.connected or not _was_connected or _observed_epoch != link.connection_epoch:
            _InvalidateSync()
        _observed_scene_pointer, _observed_epoch = scene_pointer, link.connection_epoch
        if link.connected:
            request = link.pop_control_request()
            if request is not None:
                _ExecuteControl(context, link, request)
            if (link.connected and context.scene is not None and _authorized_epoch == link.connection_epoch
                    and _synced_scene_pointer == _ScenePointer(context.scene)):
                dirty_tracker.flush(context, link)
    except Exception as error:
        traceback.print_exc()
        _InvalidateSync()
        link.disconnect()
        link.last_error = f"Live Link failed: {error}"
    finally:
        _was_connected = link.connected
    return 0.05


def register():
    global _timer_running
    for cls in _classes:
        bpy.utils.register_class(cls)
    bpy.types.Scene.ailu_live_link_host = bpy.props.StringProperty(name="Host", default="127.0.0.1")
    bpy.types.Scene.ailu_live_link_port = bpy.props.IntProperty(name="Port", default=17777, min=1, max=65535)
    bpy.types.Scene.ailu_live_link_auto_reconnect = bpy.props.BoolProperty(name="Auto Reconnect", default=True)
    dirty_tracker.install_handler()
    if _on_load not in bpy.app.handlers.load_post:
        bpy.app.handlers.load_post.append(_on_load)
    if not bpy.app.timers.is_registered(_timer):
        bpy.app.timers.register(_timer, first_interval=0.5, persistent=True)
        _timer_running = True


def unregister():
    global _timer_running
    dirty_tracker.remove_handler()
    if _on_load in bpy.app.handlers.load_post:
        bpy.app.handlers.load_post.remove(_on_load)
    connection.connection.disconnect()
    if bpy.app.timers.is_registered(_timer):
        bpy.app.timers.unregister(_timer)
    for name in ("ailu_live_link_host", "ailu_live_link_port", "ailu_live_link_auto_reconnect"):
        if hasattr(bpy.types.Scene, name):
            delattr(bpy.types.Scene, name)
    for cls in reversed(_classes):
        bpy.utils.unregister_class(cls)
