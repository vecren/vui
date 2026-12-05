package io.vui;

import android.content.Context;
import android.graphics.Rect;
import android.os.Build;
import android.os.Bundle;
import android.util.SparseArray;
import android.view.InputDevice;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewParent;
import android.view.accessibility.AccessibilityEvent;
import android.view.accessibility.AccessibilityManager;
import android.view.accessibility.AccessibilityNodeInfo;
import android.view.accessibility.AccessibilityNodeProvider;
import java.lang.reflect.Method;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Locale;

final class VuiAccessibility extends AccessibilityNodeProvider {
    private static final int NONE = 0;
    private static final Node[] EMPTY = new Node[0];
    private static final String SLIDER = "android.widget.SeekBar";
    private static final String PROGRESS_BAR = "android.widget.ProgressBar";
    private static final String TEXT_FIELD = "android.widget.EditText";
    private static final String TAB_LIST = "android.widget.TabWidget";
    private static final String ROLE_DESCRIPTION = "AccessibilityNodeInfo.roleDescription";
    private static final int CONTENT_EVENT_INTERVAL_MS = 100;
    private static final int CHECKED = 1, PARTIALLY_CHECKED = 2;
    private static final String PARTIAL_DESCRIPTION = "Partially checked";
    private static final String EXPANDED_STATE_KEY = "androidx.view.accessibility.AccessibilityNodeInfoCompat.EXPANDED_STATE_KEY";

    private static final class Api36 {
        // These public methods are unavailable when compiling against older SDKs.
        private static final Method SET_CHECKED = intMethod("setChecked");
        private static final Method SET_EXPANDED_STATE = intMethod("setExpandedState");

        private static Method intMethod(String name) {
            try {
                return AccessibilityNodeInfo.class.getMethod(name, int.class);
            } catch (NoSuchMethodException | SecurityException unavailable) {
                return null;
            }
        }

        static boolean setPartial(AccessibilityNodeInfo info) {
            return invoke(SET_CHECKED, info, PARTIALLY_CHECKED);
        }

        static boolean setExpandedState(AccessibilityNodeInfo info, int state) {
            return invoke(SET_EXPANDED_STATE, info, state);
        }

        private static boolean invoke(Method setter, AccessibilityNodeInfo info, int value) {
            if (setter == null) return false;
            try {
                setter.invoke(info, value);
                return true;
            } catch (ReflectiveOperationException unavailable) {
                return false;
            }
        }
    }

    private static final class Identity {
        final long session, generation, mount, linkRevision, link;
        final int slot;
        int virtualId;

        Identity(long session, int slot, long generation, long mount, long linkRevision, long link) {
            this.session = session;
            this.slot = slot;
            this.generation = generation;
            this.mount = mount;
            this.linkRevision = linkRevision;
            this.link = link;
        }

        @Override public boolean equals(Object value) {
            if (!(value instanceof Identity)) return false;
            Identity other = (Identity)value;
            return session == other.session && slot == other.slot && generation == other.generation &&
                mount == other.mount && linkRevision == other.linkRevision && link == other.link;
        }

        @Override public int hashCode() {
            int result = 31 * Long.hashCode(session) + slot;
            result = 31 * result + Long.hashCode(generation);
            result = 31 * result + Long.hashCode(mount);
            result = 31 * result + Long.hashCode(linkRevision);
            return 31 * result + Long.hashCode(link);
        }
    }

    static final class Node {
        private final Identity key, parent;
        final String className, label, value, longPressLabel;
        final Rect bounds;
        final int activate, forward, backward, focus, checked, scrollToPosition, rows, columns, itemRow, itemColumn,
                  expandedState, liveRegion, longPress;
        final boolean collection, enabled, focused, tab, linkRole, selected, password;
        final float progressMinimum, progressMaximum, progressValue;
        final ArrayList<Integer> children = new ArrayList<>();
        int id, parentId;

        Node(long session, int slot, long generation, long mount, long linkRevision, long link,
             long parentSession, int parentSlot, long parentGeneration, long parentMount,
             long parentLinkRevision, long parentLink,
             String className, String label, String value, float left, float top, float right, float bottom,
             int activate, int forward, int backward, int focus, int checked, int scrollToPosition,
             int rows, int columns, int itemRow, int itemColumn, int expandedState, int liveRegion,
             boolean collection, boolean enabled, boolean focused, boolean tab, boolean linkRole, boolean selected,
             boolean password,
             float progressMinimum, float progressMaximum, float progressValue, int longPress, String longPressLabel) {
            key = new Identity(session, slot, generation, mount, linkRevision, link);
            parent = parentSession == 0 ? null : new Identity(parentSession, parentSlot, parentGeneration, parentMount,
                parentLinkRevision, parentLink);
            this.className = className;
            this.label = label;
            this.value = value;
            bounds = new Rect((int)Math.floor(left), (int)Math.floor(top), (int)Math.ceil(right), (int)Math.ceil(bottom));
            this.activate = activate;
            this.forward = forward;
            this.backward = backward;
            this.focus = focus;
            this.checked = checked;
            this.scrollToPosition = scrollToPosition;
            this.rows = rows;
            this.columns = columns;
            this.itemRow = itemRow;
            this.itemColumn = itemColumn;
            this.expandedState = expandedState;
            this.liveRegion = liveRegion;
            this.collection = collection;
            this.enabled = enabled;
            this.focused = focused;
            this.tab = tab;
            this.linkRole = linkRole;
            this.selected = selected;
            this.password = password;
            this.progressMinimum = progressMinimum;
            this.progressMaximum = progressMaximum;
            this.progressValue = progressValue;
            this.longPress = longPress;
            this.longPressLabel = longPressLabel;
        }

        boolean sameContent(Node other) {
            return id == other.id && parentId == other.parentId && bounds.equals(other.bounds) &&
                className.equals(other.className) && label.equals(other.label) && value.equals(other.value) &&
                activate == other.activate && longPress == other.longPress && longPressLabel.equals(other.longPressLabel) &&
                forward == other.forward && backward == other.backward &&
                focus == other.focus && checked == other.checked && scrollToPosition == other.scrollToPosition &&
                rows == other.rows && columns == other.columns && collection == other.collection &&
                itemRow == other.itemRow && itemColumn == other.itemColumn &&
                expandedState == other.expandedState && liveRegion == other.liveRegion &&
                enabled == other.enabled && focused == other.focused && tab == other.tab && linkRole == other.linkRole &&
                selected == other.selected && password == other.password &&
                progressMinimum == other.progressMinimum && progressMaximum == other.progressMaximum &&
                Float.compare(progressValue, other.progressValue) == 0;
        }

        boolean clickable() { return activate != NONE && !(tab && selected); }

        boolean screenReaderFocusable() {
            return !label.isEmpty() || !value.isEmpty() || activate != NONE || longPress != NONE || focus != NONE ||
                forward != NONE || backward != NONE || scrollToPosition != NONE || checked >= 0 ||
                tab || PROGRESS_BAR.equals(className);
        }

        String stateDescription(boolean nativePartial) {
            return value.isEmpty() && checked == PARTIALLY_CHECKED && !nativePartial ? PARTIAL_DESCRIPTION : value;
        }

        int liveRegionChanges(Node previous) {
            if (liveRegion == View.ACCESSIBILITY_LIVE_REGION_NONE || password || (label.isEmpty() && value.isEmpty()))
                return 0;
            if (previous != null && (previous.liveRegion == View.ACCESSIBILITY_LIVE_REGION_NONE || previous.password))
                previous = null;
            String oldLabel = previous == null ? "" : previous.label;
            String oldValue = previous == null ? "" : previous.value;
            boolean editor = TEXT_FIELD.equals(className);
            int changes = 0;
            if (!label.equals(oldLabel)) {
                changes |= editor ? AccessibilityEvent.CONTENT_CHANGE_TYPE_CONTENT_DESCRIPTION
                    : AccessibilityEvent.CONTENT_CHANGE_TYPE_TEXT;
            }
            if (!value.equals(oldValue)) {
                changes |= editor ? AccessibilityEvent.CONTENT_CHANGE_TYPE_TEXT
                    : AccessibilityEvent.CONTENT_CHANGE_TYPE_STATE_DESCRIPTION;
            }
            return changes;
        }
    }

    private final VuiView view;
    private final AccessibilityManager manager;
    private final AccessibilityManager.AccessibilityStateChangeListener stateListener = enabled -> stateChanged();
    private final AccessibilityManager.TouchExplorationStateChangeListener explorationListener = enabled -> {
        if (!enabled) updateHover(NONE);
    };
    // A slot can keep its ID while hidden. Reusing the slot with a new mount always gets a fresh ID.
    private final SparseArray<Identity> identities = new SparseArray<>();
    private final Runnable contentChanged = this::sendContentChanged;
    private State state = new State();
    private long nextId = 1;
    private int accessibilityFocus = NONE, hover = NONE;
    private boolean attached, enabled, contentPending;

    private static final class State {
        final Node[] order;
        final SparseArray<Node> nodes = new SparseArray<>();
        final HashMap<Identity, Node> links = new HashMap<>();
        final ArrayList<Integer> roots = new ArrayList<>();
        int inputFocus = NONE;

        State() { this(EMPTY); }
        State(Node[] order) { this.order = order; }
    }

    VuiAccessibility(VuiView view) {
        this.view = view;
        manager = (AccessibilityManager)view.getContext().getSystemService(Context.ACCESSIBILITY_SERVICE);
    }

    void attach() {
        if (manager == null || attached) return;
        attached = true;
        manager.addAccessibilityStateChangeListener(stateListener);
        manager.addTouchExplorationStateChangeListener(explorationListener);
        stateChanged();
    }

    void detach() {
        if (!attached) return;
        attached = enabled = false;
        manager.removeAccessibilityStateChangeListener(stateListener);
        manager.removeTouchExplorationStateChangeListener(explorationListener);
        reset();
        view.removeCallbacks(contentChanged);
        contentPending = false;
    }

    boolean enabled() { return enabled; }

    private void stateChanged() {
        enabled = attached && manager.isEnabled();
        if (enabled()) view.schedulePump();
        else reset();
    }

    void reset() { if (state.order.length != 0) publish(EMPTY); }

    void publish(Node[] nodes) {
        if (nodes == null) return;
        State old = state;
        State next = new State(nodes);
        boolean changed = nodes.length != old.order.length;
        for (Node node : nodes) {
            if (node.key.linkRevision != 0) {
                Node previous = old.links.get(node.key);
                if (previous != null) node.id = previous.id;
                else if (nextId < Integer.MAX_VALUE) node.id = (int)nextId++;
                else continue;
                next.links.put(node.key, node);
            } else {
                Identity identity = identities.get(node.key.slot);
                if (!node.key.equals(identity)) {
                    if (nextId >= Integer.MAX_VALUE) continue;
                    identity = node.key;
                    identity.virtualId = (int)nextId++;
                    identities.put(identity.slot, identity);
                }
                node.id = identity.virtualId;
            }
            next.nodes.put(node.id, node);
            if (node.focused) next.inputFocus = node.id;
        }
        for (int index = 0; index < nodes.length; ++index) {
            Node node = nodes[index];
            if (node.id == NONE) continue;
            Node parentNode = null;
            if (node.parent != null) {
                if (node.parent.linkRevision != 0) parentNode = next.links.get(node.parent);
                else {
                    Identity parent = identities.get(node.parent.slot);
                    if (node.parent.equals(parent)) parentNode = next.nodes.get(parent.virtualId);
                }
            }
            node.parentId = parentNode == null ? HOST_VIEW_ID : parentNode.id;
            if (parentNode == null) next.roots.add(node.id);
            else parentNode.children.add(node.id);
            if (!changed && !node.sameContent(old.order[index])) changed = true;
        }
        state = next;
        for (Node node : nodes) {
            if (node.id == NONE) continue;
            Node previous = old.nodes.get(node.id);
            if (node.tab && node.selected && previous != null && !previous.selected)
                send(node.id, node, AccessibilityEvent.TYPE_VIEW_SELECTED);
            int changes = node.liveRegionChanges(previous);
            if (changes != 0)
                send(node.id, node, AccessibilityEvent.TYPE_WINDOW_CONTENT_CHANGED, changes);
        }
        if (accessibilityFocus != NONE && next.nodes.get(accessibilityFocus) == null) {
            int previous = accessibilityFocus;
            accessibilityFocus = NONE;
            send(previous, old.nodes.get(previous), AccessibilityEvent.TYPE_VIEW_ACCESSIBILITY_FOCUS_CLEARED);
        }
        if (hover != NONE && next.nodes.get(hover) == null) {
            int previous = hover;
            hover = NONE;
            send(previous, old.nodes.get(previous), AccessibilityEvent.TYPE_VIEW_HOVER_EXIT);
        }
        if (next.inputFocus != NONE && next.inputFocus != old.inputFocus)
            send(next.inputFocus, next.nodes.get(next.inputFocus), AccessibilityEvent.TYPE_VIEW_FOCUSED);
        if (changed && enabled()) {
            if (old.order.length == 0 || next.order.length == 0) {
                view.removeCallbacks(contentChanged);
                sendContentChanged();
            } else if (!contentPending) {
                contentPending = true;
                view.postDelayed(contentChanged, CONTENT_EVENT_INTERVAL_MS);
            }
        }
    }

    @Override public AccessibilityNodeInfo createAccessibilityNodeInfo(int id) {
        if (!enabled()) return null;
        if (id == HOST_VIEW_ID) {
            AccessibilityNodeInfo info = AccessibilityNodeInfo.obtain(view);
            view.onInitializeAccessibilityNodeInfo(info);
            if (state.inputFocus != NONE) info.setFocused(false);
            for (int child : state.roots) info.addChild(view, child);
            return info;
        }
        Node node = state.nodes.get(id);
        if (node == null) return null;
        AccessibilityNodeInfo info = AccessibilityNodeInfo.obtain(view, id);
        info.setParent(view, node.parentId);
        for (int child : node.children) info.addChild(view, child);
        info.setPackageName(view.getContext().getPackageName());
        info.setClassName(node.className);
        info.setPassword(node.password);
        info.setLiveRegion(node.password ? View.ACCESSIBILITY_LIVE_REGION_NONE : node.liveRegion);
        info.setSelected(node.selected);
        if (node.expandedState != 0 && (Build.VERSION.SDK_INT < 36 || !Api36.setExpandedState(info, node.expandedState)))
            info.getExtras().putInt(EXPANDED_STATE_KEY, node.expandedState);
        if (node.tab) info.getExtras().putCharSequence(ROLE_DESCRIPTION, "Tab");
        else if (node.linkRole) info.getExtras().putCharSequence(ROLE_DESCRIPTION, "Link");
        boolean nativePartial = false;
        if (node.checked >= 0) {
            info.setCheckable(true);
            nativePartial = node.checked == PARTIALLY_CHECKED && Build.VERSION.SDK_INT >= 36 && Api36.setPartial(info);
            if (!nativePartial) info.setChecked(node.checked == CHECKED);
        }
        if (TEXT_FIELD.equals(node.className)) {
            info.setText(node.value);
            if (!node.label.isEmpty()) info.setContentDescription(node.label);
            info.setEditable(true);
        } else {
            if (!node.label.isEmpty()) info.setText(node.label);
            String description = node.stateDescription(nativePartial);
            if (!description.isEmpty()) info.setStateDescription(description);
        }
        info.setEnabled(node.enabled);
        info.setScreenReaderFocusable(node.screenReaderFocusable());
        info.setFocusable(node.focus != NONE || node.focused);
        info.setFocused(node.focused);
        info.setAccessibilityFocused(id == accessibilityFocus);
        info.setClickable(node.clickable());
        info.setLongClickable(node.enabled && node.longPress != NONE);
        info.setScrollable(!SLIDER.equals(node.className) && (node.forward != NONE || node.backward != NONE));
        if (node.collection) {
            int mode = TAB_LIST.equals(node.className) ? AccessibilityNodeInfo.CollectionInfo.SELECTION_MODE_SINGLE
                : AccessibilityNodeInfo.CollectionInfo.SELECTION_MODE_NONE;
            info.setCollectionInfo(AccessibilityNodeInfo.CollectionInfo.obtain(node.rows, node.columns, false, mode));
        }
        if (node.itemRow >= 0 && node.itemColumn >= 0)
            info.setCollectionItemInfo(AccessibilityNodeInfo.CollectionItemInfo.obtain(
                node.itemRow, 1, node.itemColumn, 1, false, node.selected));
        if (!Float.isNaN(node.progressValue))
            info.setRangeInfo(AccessibilityNodeInfo.RangeInfo.obtain(AccessibilityNodeInfo.RangeInfo.RANGE_TYPE_FLOAT,
                node.progressMinimum, node.progressMaximum, node.progressValue));
        if (node.enabled) {
            if (node.clickable()) info.addAction(AccessibilityNodeInfo.AccessibilityAction.ACTION_CLICK);
            if (node.longPress != NONE) info.addAction(node.longPressLabel.isEmpty()
                ? AccessibilityNodeInfo.AccessibilityAction.ACTION_LONG_CLICK
                : new AccessibilityNodeInfo.AccessibilityAction(AccessibilityNodeInfo.ACTION_LONG_CLICK, node.longPressLabel));
            if (node.forward != NONE) info.addAction(AccessibilityNodeInfo.AccessibilityAction.ACTION_SCROLL_FORWARD);
            if (node.backward != NONE) info.addAction(AccessibilityNodeInfo.AccessibilityAction.ACTION_SCROLL_BACKWARD);
            if (node.scrollToPosition != NONE)
                info.addAction(AccessibilityNodeInfo.AccessibilityAction.ACTION_SCROLL_TO_POSITION);
            if (node.focus != NONE && !node.focused) info.addAction(AccessibilityNodeInfo.AccessibilityAction.ACTION_FOCUS);
        }
        if (id == accessibilityFocus) info.addAction(AccessibilityNodeInfo.AccessibilityAction.ACTION_CLEAR_ACCESSIBILITY_FOCUS);
        else if (node.screenReaderFocusable()) info.addAction(AccessibilityNodeInfo.AccessibilityAction.ACTION_ACCESSIBILITY_FOCUS);
        setBounds(info, node);
        return info;
    }

    private void setBounds(AccessibilityNodeInfo info, Node node) {
        Rect bounds = new Rect(node.bounds);
        Node parent = state.nodes.get(node.parentId);
        if (parent != null) bounds.offset(-parent.bounds.left, -parent.bounds.top);
        info.setBoundsInParent(bounds);
        bounds.set(node.bounds);
        Rect visible = new Rect();
        info.setVisibleToUser(view.isShown() && view.getLocalVisibleRect(visible) && bounds.intersect(visible));
        int[] origin = new int[2];
        view.getLocationOnScreen(origin);
        bounds.offset(origin[0], origin[1]);
        info.setBoundsInScreen(bounds);
    }

    @Override public AccessibilityNodeInfo findFocus(int focus) {
        if (focus == AccessibilityNodeInfo.FOCUS_ACCESSIBILITY) return createAccessibilityNodeInfo(accessibilityFocus);
        if (focus == AccessibilityNodeInfo.FOCUS_INPUT) return createAccessibilityNodeInfo(state.inputFocus);
        return null;
    }

    @Override public List<AccessibilityNodeInfo> findAccessibilityNodeInfosByText(String text, int id) {
        ArrayList<AccessibilityNodeInfo> result = new ArrayList<>();
        if (!enabled() || text == null || text.isEmpty()) return result;
        String query = text.toLowerCase(Locale.ROOT);
        for (Node node : state.order) {
            if (node.id == NONE || !(node.label.toLowerCase(Locale.ROOT).contains(query) ||
                node.value.toLowerCase(Locale.ROOT).contains(query))) continue;
            Node ancestor = node;
            while (id != HOST_VIEW_ID && ancestor != null && ancestor.id != id)
                ancestor = state.nodes.get(ancestor.parentId);
            if (id == HOST_VIEW_ID || ancestor != null) result.add(createAccessibilityNodeInfo(node.id));
        }
        return result;
    }

    @Override public boolean performAction(int id, int action, Bundle arguments) {
        if (!enabled()) return false;
        if (id == HOST_VIEW_ID) return view.performAccessibilityAction(action, arguments);
        Node node = state.nodes.get(id);
        if (node == null) return false;
        if (action == AccessibilityNodeInfo.ACTION_CLEAR_ACCESSIBILITY_FOCUS) {
            if (accessibilityFocus != id) return false;
            accessibilityFocus = NONE;
            send(id, node, AccessibilityEvent.TYPE_VIEW_ACCESSIBILITY_FOCUS_CLEARED);
            return true;
        }
        if (action == AccessibilityNodeInfo.ACTION_ACCESSIBILITY_FOCUS) {
            if (accessibilityFocus == id || !node.screenReaderFocusable()) return false;
            int previous = accessibilityFocus;
            accessibilityFocus = id;
            send(previous, state.nodes.get(previous), AccessibilityEvent.TYPE_VIEW_ACCESSIBILITY_FOCUS_CLEARED);
            send(id, node, AccessibilityEvent.TYPE_VIEW_ACCESSIBILITY_FOCUSED);
            return true;
        }
        if (!node.enabled) return false;
        int nativeAction, row = -1, column = -1;
        boolean scrollToPosition = action == AccessibilityNodeInfo.AccessibilityAction.ACTION_SCROLL_TO_POSITION.getId();
        if (scrollToPosition) {
            if (arguments == null || node.scrollToPosition == NONE) return false;
            row = arguments.getInt(AccessibilityNodeInfo.ACTION_ARGUMENT_ROW_INT, 0);
            column = arguments.getInt(AccessibilityNodeInfo.ACTION_ARGUMENT_COLUMN_INT, 0);
            if (row < 0 || column < 0) return false;
            nativeAction = node.scrollToPosition;
        } else switch (action) {
            case AccessibilityNodeInfo.ACTION_CLICK: nativeAction = node.clickable() ? node.activate : NONE; break;
            case AccessibilityNodeInfo.ACTION_LONG_CLICK: nativeAction = node.longPress; break;
            case AccessibilityNodeInfo.ACTION_SCROLL_FORWARD: nativeAction = node.forward; break;
            case AccessibilityNodeInfo.ACTION_SCROLL_BACKWARD: nativeAction = node.backward; break;
            case AccessibilityNodeInfo.ACTION_FOCUS:
                if (node.focus == NONE || node.focused || !view.requestFocus()) return false;
                nativeAction = node.focus;
                break;
            default: return false;
        }
        Identity key = node.key;
        if (nativeAction == NONE ||
            !view.performSemantics(key.session, key.slot, key.generation, key.mount, key.linkRevision, key.link,
                nativeAction, row, column))
            return false;
        if (action == AccessibilityNodeInfo.ACTION_CLICK)
            send(id, node, AccessibilityEvent.TYPE_VIEW_CLICKED);
        else if (action == AccessibilityNodeInfo.ACTION_LONG_CLICK)
            send(id, node, AccessibilityEvent.TYPE_VIEW_LONG_CLICKED);
        else if (action == AccessibilityNodeInfo.ACTION_SCROLL_FORWARD ||
                 action == AccessibilityNodeInfo.ACTION_SCROLL_BACKWARD || scrollToPosition)
            send(id, node, SLIDER.equals(node.className) ? AccessibilityEvent.TYPE_VIEW_SELECTED : AccessibilityEvent.TYPE_VIEW_SCROLLED);
        return true;
    }

    boolean hover(MotionEvent event) {
        if (!enabled() || !manager.isTouchExplorationEnabled() || !event.isFromSource(InputDevice.SOURCE_TOUCHSCREEN))
            return false;
        switch (event.getActionMasked()) {
            case MotionEvent.ACTION_HOVER_ENTER:
            case MotionEvent.ACTION_HOVER_MOVE:
                int id = NONE;
                for (int i = state.order.length - 1; i >= 0; --i) {
                    Node node = state.order[i];
                    if (node.id != NONE && node.screenReaderFocusable() &&
                        node.bounds.contains((int)Math.floor(event.getX()), (int)Math.floor(event.getY()))) {
                        id = node.id;
                        break;
                    }
                }
                updateHover(id);
                return true;
            case MotionEvent.ACTION_HOVER_EXIT:
                updateHover(NONE);
                return true;
            default: return false;
        }
    }

    private void updateHover(int id) {
        if (hover == id) return;
        int previous = hover;
        hover = id;
        send(id, state.nodes.get(id), AccessibilityEvent.TYPE_VIEW_HOVER_ENTER);
        send(previous, state.nodes.get(previous), AccessibilityEvent.TYPE_VIEW_HOVER_EXIT);
    }

    private void sendContentChanged() {
        contentPending = false;
        send(HOST_VIEW_ID, null, AccessibilityEvent.TYPE_WINDOW_CONTENT_CHANGED);
    }

    private void send(int id, Node node, int type) {
        send(id, node, type, node == null ? AccessibilityEvent.CONTENT_CHANGE_TYPE_SUBTREE : 0);
    }

    private void send(int id, Node node, int type, int contentChanges) {
        if (!enabled() || id == NONE) return;
        ViewParent parent = view.getParent();
        if (parent == null) return;
        AccessibilityEvent event = AccessibilityEvent.obtain(type);
        event.setSource(view, id);
        event.setPackageName(view.getContext().getPackageName());
        event.setContentChangeTypes(contentChanges);
        if (node != null) {
            event.setClassName(node.className);
            event.setPassword(node.password);
            event.setEnabled(node.enabled);
            event.setChecked(node.checked == CHECKED);
            if (!node.label.isEmpty()) event.setContentDescription(node.label);
            String description = node.stateDescription(false);
            if (!description.isEmpty()) event.getText().add(description);
        } else {
            event.setClassName(view.getAccessibilityClassName());
        }
        parent.requestSendAccessibilityEvent(view, event);
    }
}
