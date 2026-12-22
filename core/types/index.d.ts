/// <reference path="./layout.d.ts" />
/// <reference path="./editor.d.ts" />
/// <reference path="./scroll.d.ts" />
/// <reference path="./media.d.ts" />
/// <reference path="./drag.d.ts" />

declare module "vui" {
  export type Key = string | number
  export interface Element {
    readonly __vuiElement: unique symbol
  }
  export type Content = Element | null | false | readonly Content[]

  export interface State<T> {
    value: T
  }
  export function state<T>(initial: T): State<T>
  export function state<T>(key: Key, initial: T): State<T>
  export function remember<T>(dependencies: readonly unknown[], make: () => T): T
  export function effect(dependencies: readonly unknown[], start: () => void | (() => void)): void
  export interface Local<T> {
    Provider(props: { value: T, children: Content }): Element
    read(): T
  }
  export function createLocal<T>(fallback: T): Local<T>
  export interface LocaleContext {
    readonly messageLocale: string
    readonly formatLocale: string
    readonly layoutDirection: "ltr" | "rtl"
  }
  export function useLocale(): LocaleContext

  export interface Modifier {
    padding(value: number): Modifier
    background(rgb: number): Modifier
    clip(radius: number): Modifier
  }
  export function modifier(): Modifier

  export interface ContextMenuEvent {
    /** Logical coordinates relative to the window. */
    readonly x: number
    readonly y: number
    /** Logical coordinates relative to the receiving node. */
    readonly localX: number
    readonly localY: number
    readonly keyboard: boolean
  }
  export interface KeyboardEvent {
    readonly key: string
    readonly repeat: boolean
    readonly shift: boolean
    readonly control: boolean
    readonly alt: boolean
    readonly meta: boolean
  }
  export interface LayoutProps {
    /** Return true to consume the event before the control's default action. */
    onKeyDown?: (event: KeyboardEvent) => boolean | void
    onKeyUp?: (event: KeyboardEvent) => boolean | void
    onFocusChange?: (focused: boolean) => void
    onHoverChange?: (hovered: boolean) => void
    key?: Key
    width?: LayoutSize
    height?: LayoutSize
    gap?: number
    padding?: number
    modifier?: Modifier
    /** Return false to offer the request to an ancestor. */
    onContextMenu?: (event: ContextMenuEvent) => boolean | void
  }
  export interface ContainerProps extends LayoutProps {
    /** Cycle through focusable descendants with Up, Down, Home and End. */
    role?: "menu"
    children?: Content
  }
  export function Column(props: ContainerProps): Element
  export function Row(props: ContainerProps): Element
  export function Stack(props: ContainerProps): Element
  export interface ScrollViewProps extends ContainerProps {
    children: Element
    /** Size the viewport to the measured content within the available width. */
    fitWidth?: boolean
    fitHeight?: boolean
  }
  export function ScrollView(props: ScrollViewProps): Element
  export function PopupHost(props: { children: Element }): Element
  export interface PopupProps {
    /** A point in window coordinates. Omit to center the panel. */
    position?: { readonly x: number, readonly y: number }
    inset?: number
    modal?: boolean
    focusFirst?: boolean
    dismissOnWindowBlur?: boolean
    /** Outside presses remain blocked by a modal even when dismissal is disabled. */
    dismissOnOutsidePress?: boolean
    /** RGB scrim behind this panel. Alpha defaults to zero. */
    backdropColor?: number
    backdropAlpha?: number
    onDismiss: () => void
    children: Element
  }
  /** Render a single panel inside PopupHost. The caller controls its lifetime. */
  export function Popup(props: PopupProps): Element
  export interface TextRun {
    text: string
    size?: number
    color?: number
    bold?: boolean
    italic?: boolean
    /** Delivered unmodified to onLink. */
    link?: string
  }
  export type TextProps = LayoutProps & {
    size?: number
    color?: number
    family?: string
    fontWeight?: number
    bold?: boolean
    italic?: boolean
    lineHeight?: number
    textAlign?: "start" | "center" | "end"
    overflow?: "clip" | "ellipsis"
    wrap?: boolean
    maxLines?: number
  } & ({ children: string | number, selectable?: boolean, onLink?: never } |
    { children: readonly (string | number | TextRun)[], selectable?: false, onLink?: (link: string) => void })
  export function Text(props: TextProps): Element
  export type ButtonProps = LayoutProps & {
    background?: number
    pressedBackground?: number
    focusedBackground?: number
    hoveredBackground?: number
    radius?: number
    copyText?: string
    onCopyResult?: (success: boolean) => void
    role?: "menuitem"
    enabled?: boolean
    onClick: () => void
  } & ({ label: string, children?: Element } | { children: string, label?: never })
  export function Button(props: ButtonProps): Element
  export function Slot(props: { children: () => Element }): Element
  export function AnimatedContent(props: LayoutProps & {
    target: Key
    durationMs?: number
    onEnd?: (finished: boolean) => void
    children: Element
  }): Element
  export interface LazyColumnProps<T> extends LayoutProps {
    items: readonly T[]
    itemKey?: (value: T, index: number) => Key
    item: (value: T, index: number) => Element
    spacing?: number
    estimatedExtent?: number
    reverseLayout?: boolean
    userScrollEnabled?: boolean
    prefetch?: boolean
  }
  export function LazyColumn<T>(props: LazyColumnProps<T>): Element
}

declare module "vui/jsx-runtime" {
  import type { Content, Element as VuiElement, Key } from "vui"

  export namespace JSX {
    type Element = VuiElement
    interface ElementChildrenAttribute { children: unknown }
    interface IntrinsicAttributes { key?: Key }
    interface IntrinsicElements {}
  }

  export function jsx<P>(type: (props: P) => VuiElement, props: P & { key?: Key }, site: number): VuiElement
  export function jsx(type: null, props: { children?: Content }, site: number): VuiElement
}
