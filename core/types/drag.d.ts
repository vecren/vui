declare module "vui" {
  /** In-page pointer drag. Coordinates are in logical units. */
  export interface DragEvent {
    readonly data: unknown
    /** Current window coordinates. */
    readonly x: number
    readonly y: number
    /** Current coordinates relative to the element receiving the event. */
    readonly localX: number
    readonly localY: number
    /** Pointer-down position in window coordinates. */
    readonly startX: number
    readonly startY: number
  }
  export interface DragEndEvent extends DragEvent {
    readonly dropped: boolean
  }
  export interface LayoutProps {
    /** Any value except undefined enables dragging after the native movement threshold. */
    dragData?: unknown
    onDragStart?: (event: DragEvent) => void
    onDragMove?: (event: DragEvent) => void
    onDragEnd?: (event: DragEndEvent) => void
    onDragCancel?: (event: DragEvent) => void
    /** A drop target receives enter, over and leave while its onDrop is present. */
    onDragEnter?: (event: DragEvent) => void
    onDragOver?: (event: DragEvent) => void
    onDragLeave?: (event: DragEvent) => void
    /** The nearest target on the hit path receives the drop. */
    onDrop?: (event: DragEvent) => void
  }
}
