declare module "vui" {
  export type Alignment = "start" | "center" | "end" | "stretch"
  export type MainAxisArrangement = "start" | "center" | "end" | "spaceBetween" | "spaceAround" | "spaceEvenly"
  export type CursorShape = "arrow" | "grab" | "grabbing" | "pointingHand"

  export interface NodeRef {
    readonly __vuiNodeRef: unique symbol
  }
  /** Retain with remember in the component owning the target. Unmount closes the reference. */
  export function createNodeRef(): NodeRef

  /** max-content measures the natural extent, then fixes it within parent and min/max constraints. */
  export type LayoutSize = number | "max-content"
  export interface LayoutProps {
    /** Share the remaining main-axis space of a bounded row or column. */
    weight?: number
    /** Defaults to true. Set false to allow a weighted child to use less than its share. */
    weightFill?: boolean
    minWidth?: number
    maxWidth?: number
    minHeight?: number
    maxHeight?: number
    /** Stretch to the available slot unless the width is explicit. */
    fillWidth?: boolean
    /** Stretch to the available slot unless the height is explicit. */
    fillHeight?: boolean
    alignX?: Alignment
    alignY?: Alignment
    nodeRef?: NodeRef
    cursor?: CursorShape
    captureCursor?: CursorShape
  }
  export interface ContainerProps {
    /** Row and Column only. */
    arrangement?: MainAxisArrangement
    /** Override the cross-axis alignment of every child in a Row or Column. */
    crossAxisAlignment?: Alignment
  }

  export interface LayoutConstraints {
    readonly minWidth: number
    readonly minHeight: number
    /** Absent on an unbounded axis. */
    readonly maxWidth?: number
    readonly maxHeight?: number
  }
  export function WithConstraints(props: LayoutProps & {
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
  export interface Modifier {
    /** Explicit edge values override horizontal and vertical defaults. */
    padding(insets: Insets): Modifier
    background(rgb: number, radius?: number): Modifier
    border(width: number, rgb: number, radius?: number): Modifier
    opacity(alpha: number): Modifier
    shadow(options: {
      color: number, blur: number, radius?: number,
      offsetX?: number, offsetY?: number, alpha?: number
    }): Modifier
    animateContentSize(): Modifier
  }

  export interface PopupProps {
    /** Use an anchor instead of position to follow the trigger as it moves. */
    anchor?: NodeRef
    placement?: "belowStart" | "belowEnd" | "aboveStart" | "aboveEnd"
    anchorGap?: number
    matchAnchorWidth?: boolean
  }
}
