declare module "vui" {
  export type Alignment = "start" | "center" | "end"
  export type MainAxisArrangement = "start" | "center" | "end" | "spaceBetween" | "spaceAround" | "spaceEvenly"
  export type CursorShape = "arrow" | "grab" | "grabbing" | "pointingHand" | "text"

  export interface NodeRef {
    readonly __vuiNodeRef: unique symbol
  }
  /** Retain with remember in the component owning the target. Unmount closes the reference. */
  export function createNodeRef(): NodeRef

  export type Preferred = number | "auto" | "fill" | "max-content"
  export type Axis = Preferred | { min?: number, max?: number, prefer?: Preferred }
  export interface RootProps {
    nodeRef?: NodeRef
    cursor?: CursorShape
    captureCursor?: CursorShape
  }
  export interface LinearProps extends RootProps {
    children?: Content
    gap?: number
    arrangement?: MainAxisArrangement
    align?: Alignment
    /** Menus cycle vertically. Toolbars form one Tab stop with arrow navigation along the layout axis. */
    role?: "menu" | "toolbar"
  }
  /** Wrap by width and distribute weight within each row. rowGap defaults to gap. */
  export function FlowRow(props: Omit<LinearProps, "role"> & { rowGap?: number, maxItemsPerRow?: number }): Element
  /** Wrap by height and distribute weight within each column. columnGap defaults to gap. */
  export function FlowColumn(props: Omit<LinearProps, "role"> & { columnGap?: number, maxItemsPerColumn?: number }): Element
  /** Equal-width tracks shared by all rows. RowItem supports alignment only. */
  export function Grid(props: Omit<LinearProps, "role" | "arrangement"> & { minColumnWidth: number, rowGap?: number }): Element
  export function Row(props: LinearProps): Element
  export function Column(props: LinearProps): Element
  export interface StackAlignment { x?: Alignment, y?: Alignment }
  export function Stack(props: RootProps & {
    children?: Content, align?: StackAlignment, role?: "menu"
  }): Element

  export interface LooseWeight { readonly __loose: unique symbol }
  /** Request at most this share. The container keeps unused space. */
  export function loose(value: number): LooseWeight
  export interface LinearItemProps {
    children: Element
    weight?: number | LooseWeight
    align?: Alignment
  }
  export function RowItem(props: LinearItemProps): Element
  export function ColumnItem(props: LinearItemProps): Element
  export function StackItem(props: { children: Element } & (
    { matchParent: true, align?: never } | { matchParent?: false, align?: StackAlignment }
  )): Element

  /** Numbers are fixed. Flexible columns grow from min by weight (default 1), up to max.
   * Optional columns collapse in ascending collapse order before required flexible columns
   * shrink below their minima. Fixed widths and gaps between visible columns are preserved. */
  export type ColumnSize = number | { min: number; max?: number; weight?: number; collapse?: number }
  /** Calculate once per table width. Omit cells with null widths from each Row. */
  export function columnWidths(available: number, columns: readonly ColumnSize[], gap?: number): (number | null)[]

  export interface LayoutConstraints {
    readonly minWidth: number
    readonly minHeight: number
    /** Absent on an unbounded axis. */
    readonly maxWidth?: number
    readonly maxHeight?: number
  }
  export function WithConstraints(props: RootProps & {
    children: (constraints: LayoutConstraints) => Element
  }): Element

  export interface Insets {
    horizontal?: number
    vertical?: number
    left?: number
    top?: number
    right?: number
    bottom?: number
  }
  export function modifier(): Modifier
  export interface Modifier {
    then(inner: Modifier): Modifier
    width(axis: Axis): Modifier
    height(axis: Axis): Modifier
    size(spec: { width?: Axis, height?: Axis }): Modifier
    padding(value: number): Modifier
    clip(radius: number): Modifier
    /** Explicit edge values override horizontal and vertical defaults. */
    padding(insets: Insets): Modifier
    background(rgb: number, radius?: number): Modifier
    border(width: number, rgb: number, radius?: number): Modifier
    opacity(alpha: number): Modifier
    shadow(options: {
      color: number, blur: number, radius?: number,
      offsetX?: number, offsetY?: number, alpha?: number,
      /** Maximum variation in blurred coverage, from 0 (default) to 1. */
      dither?: number
    }): Modifier
    /** Hover covers the whole control. Press follows the host button or an explicit primary button. */
    interactionLayer(options: {
      color: number, hoverAlpha: number, pressAlpha: number,
      radius?: number, pressDurationMs?: number, pressSource?: NodeRef
    }): Modifier
    animateContentSize(): Modifier
  }

  export type PopupPlacement =
    | { kind: "center" }
    | { kind: "point", x: number, y: number }
    | { kind: "anchor", anchor: NodeRef, side?: "belowStart" | "belowEnd" | "aboveStart" | "aboveEnd",
        gap?: number, widthPolicy?: "content" | "anchor" | "atLeastAnchor" }
}
