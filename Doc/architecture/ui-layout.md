# UI layout

## Ownership and update

`Widget` owns a root `UIElement`. Elements own their children and each child has a slot created by its parent.
`UIElement::MeasureDesiredSize` reports a desired size; containers arrange children into local rectangles during
`Update`. Slot size policies are interpreted by the parent. Several controls also apply fixed slot dimensions when
reporting desired size, independently for each axis. The API does not provide an available-size constraint and does
not define width-dependent text wrapping.

Layout invalidation propagates towards ancestors; an allocation change also invalidates descendants. Transform
invalidation propagates downwards. Use `SetPadding` to change padding so the content rectangle and layout are
invalidated; `SlotPadding` is read-only. Slot setters and reflected property changes invalidate their owning element.

## Visibility

`kVisible` participates in layout, drawing and hit testing. `kHide` retains layout space but is not drawn or hit
tested. `kCollapsed` is excluded from parent layout and is also hidden. `SetVisible(false)` retains the historical
hidden-and-occupying-space behavior; use `SetVisibility(kCollapsed)` for no layout space. `SetVisible(true)` restores
visible participation. The existing serialized `kVisible` and `kHide` values retain their numeric values.

## Containers and slots

- `LinearBox` distributes remaining main-axis space among Fill children by nonnegative weight after fixed/auto sizes
  and margins. Fixed and Auto children may overflow if space is insufficient. Cross-axis size policy selects the size;
  cross alignment positions it. A collapsed child consumes no slot or margin.
- `Canvas` uses position and fixed size, or the child's desired size when size-to-content is set. Anchor layout is
  enabled by `_use_anchor_layout`: child origin equals the parent content origin plus anchor times content size plus
  position, minus the alignment fraction of child size. Old serialized slots without the flag retain their legacy
  position semantics. Desired size does not solve the circular dependency between an anchor and parent size.
- `Border` arranges one child inside its padding and margins. Legacy slots retain left positioning; the serialized
  `_use_border_alignment` flag enables explicit cross alignment. `CrossAlignment` enables this flag.
- `ScrollView` overlays its direct children; use a LinearBox as a child for a sequence. Scroll offsets belong to the
  parent and compose with each child's transform. The viewport excludes padding and visible scrollbar space. ScrollView
  and ListView use a window-space axis-aligned scissor bounding the transformed viewport; rotation is not clipped
  exactly. ListView size-to-content uses its content box's desired height.

`ListView`, `TreeView` and `Dropdown` rebind their internal content pointers after deserialization. A Dropdown with
missing standard content creates a usable hierarchy while retaining other loaded children. Canvas and Border layout
compatibility flags are serialized; changes to their interpretation must account for old assets and Widget Designer.
Widget Designer clamps edited design sizes to 16383 and applies the same limit when sizing its preview render target,
keeping it below the engine's strict 16384 texture assertion.

## Validation boundary

Coordinate and serialization smoke tests exercise representative layout paths. Live Editor window captures additionally
cover scroll clipping, Dropdown popups, TreeView drag indicators and Widget Designer move/resize/undo/redo/anchor drag.
Exact rotated clipping and third-party custom layouts remain outside that coverage; the completed UI layout ExecPlan
records the evidence and follow-ups.
