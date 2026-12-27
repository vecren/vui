declare module "vui" {
  export interface ScrollBoundaries {
    readonly canScrollForward: boolean
    readonly canScrollBackward: boolean
  }

  export interface ScrollState extends ScrollBoundaries {
    readonly __scrollState: unique symbol
    readonly offset: number
    readonly maxOffset: number
    scrollTo(offset: number): void
    animateScrollTo(offset: number, durationMs?: number): void
  }
  export function createScrollState(): ScrollState
  export interface ScrollViewProps {
    state?: ScrollState
    userScrollEnabled?: boolean
    /** Enable drag and fling in addition to wheel scrolling. Defaults to false. */
    dragScrollEnabled?: boolean
  }

  export interface LazyState extends ScrollBoundaries {
    readonly __lazyState: unique symbol
    readonly firstVisibleIndex: number
    readonly firstVisibleOffset: number
    /** Highest visible logical item index, or -1 before any item is visible. */
    readonly lastVisibleIndex: number
    readonly itemCount: number
    /** Checks visible rows in logical order, excluding prefetched items. */
    nearEnd(remaining?: number): boolean
    scrollToItem(index: number, offset?: number): void
    animateScrollToItem(index: number, offset?: number, durationMs?: number): void
  }
  export function createLazyState(): LazyState
  export interface LazyColumnProps<T> {
    state?: LazyState
    /** Position a short list within its viewport. The default follows reverseLayout. */
    arrangement?: MainAxisArrangement
  }
}
