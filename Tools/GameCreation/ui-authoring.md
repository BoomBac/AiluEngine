# Game UI authoring

The Python builder produces ordinary WidgetAssets. The Editor owns validation, asset identity, Undo, dirty state and saving. The game uses the existing Lua UI API and GameUIService. No Python runs in Engine or Player.

## Create

~~~python
ui = game.UI()
hud = ui.canvas(id="HudRoot", children=[
    ui.column(id="Dashboard", position=(24, 24), size=(340, 270), padding=12, spacing=8, children=[
        ui.text("Park", id="TitleText", role="emphasis", font_size=24, size=(316, 32)),
        ui.text("0", id="BalanceText", size=(316, 32)),
        ui.text("0", id="VisitorsText", size=(316, 32)),
        ui.progress(id="CapacityBar", value=0.0, size=(316, 20)),
        ui.button("Build", id="BuildButton", size=(316, 40)),
        ui.button("Pause", id="PauseButton", size=(316, 40)),
    ]),
])
created = ui.create("project://UI/ParkHud.alasset", hud, design_size=(1280, 720))
~~~

The example uses fixed logical sizes. Check the available height after padding and spacing. Canvas children use position and size; rows and columns use the native LinearSlot. An explicit size fixes both axes. Without one, the linear slot uses native automatic sizing on the main axis and fills the cross axis. Margin accepts a number or left/top/right/bottom values. Row and column spacing is represented by the leading margin of each child after the first. Border accepts one child and applies its inset through that child's margin. Padding is applied to the container itself for canvas, row and column.

The builder also provides ui.row, ui.border, ui.image, ui.dashboard and ui.pause_menu. For example

~~~python
menu = ui.pause_menu(id="PausePanel", title="Paused", actions=[("ResumeButton", "Resume")],
                     position=(440, 200), size=(400, 220))
ui.create("project://UI/Pause.alasset", ui.canvas(id="PauseRoot", children=[menu]))
~~~

Image takes a canonical project:// or engine:// Texture2D URI. The SDK resolves and checks the asset type; native validation also checks texture identity. Text and buttons accept role="body", "emphasis" or "monospace" and an optional font_size. Controls inherit the runtime UI theme and native interaction states. The presets are layout recipes, and do not modify shared themes or depend on nonserialized style IDs.

## Identity and edits

IDs are required, unique within the widget, and remain stable across compilation when the URI and ID are unchanged. The generated GUID identifies an authored element. A runtime instance has its own handle. A button's text child is named <button-id>.label. Renaming an ID changes its GUID, so update Lua references deliberately.

Create validates the draft through ui.validate and calls asset.create. Repeating the same creation reuses the asset when the native content matches. Different existing content produces a conflict. The compile method returns a draft body for inspection without writing. Pass namespace=uri when comparing persistent GUIDs.

Use targeted edits for an existing asset

~~~python
current = ui.inspect("project://UI/ParkHud.alasset")
edited = ui.add_child("project://UI/ParkHud.alasset", "Dashboard",
                      ui.button("Help", id="HelpButton", size=(316, 40), margin=(0, 8, 0, 0)),
                      expected_revision=current["revision"])
ui.save("project://UI/ParkHud.alasset", expected_revision=edited["revision"])
~~~

ui.add_child inserts a new subtree into the named parent using its native slot. Its default index appends. Spacing from a previous builder invocation is not inferred for new children, so supply a margin when needed. ui.set_text changes an existing Text node by name. Both methods inspect the requested revision, reject dirty or stale assets, validate the proposed patch and submit it through ui.patch. Other fields and children remain untouched. The native owner rechecks the revision at commit and records Undo. Save explicitly after a patch. If an Editor has unsaved changes, save or discard them in the Editor and inspect again. If the revision changed, review the current content before retrying.

Local WidgetError includes a code, node_id, path and, when relevant, expected and actual values. Native validation errors retain the Editor's diagnostics. The schema supplies actual control and child-slot types and limits. Unsupported slots, duplicate IDs, invalid values and oversized trees fail before writing.

## Runtime binding and verification

Attach the saved WidgetAsset through the scene's existing HUD workflow or instantiate it using the existing Lua UI API. Use authored element GUIDs or names with that API to update text and progress and subscribe to button events. Keep subscriptions owned by the script lifecycle and remove them on teardown or reload. Scene HUDs are borrowed; independently created menus must be removed by their owner. See Doc/architecture/game-ui.md for the current API and lifecycle.

Use ui.validate_layout and the native UI preview to inspect actual geometry at the intended resolutions. Layout validation and preview transport do not establish physical input or visual acceptance. Verify actual input in GameView or Player and capture the rendered result when needed.
