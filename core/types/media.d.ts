declare module "vui" {
  export interface SvgPicture {
    readonly __vuiSvgPicture: unique symbol
  }
  /** Whether this VUI build includes the SVG renderer. */
  export function svgAvailable(): boolean
  /** Prepare a reusable picture. Throws if SVG is unavailable or the source is unsupported. */
  export function createSvg(source: string): SvgPicture
  export interface SvgProps extends LayoutProps {
    picture: SvgPicture
    /** RGB value for SVG currentColor. Defaults to black. */
    color?: number
    /** Center the drawing in a square of this size. Otherwise draw into the full element. */
    size?: number
  }
  export function Svg(props: SvgProps): Element

  export interface ImageSource {
    readonly __vuiImageSource: unique symbol
  }
  /** Snapshot tightly packed sRGB RGBA8 pixels, with exactly four bytes per pixel. */
  export function createImage(width: number, height: number, rgba: Uint8Array): ImageSource
  export interface ImageProps extends LayoutProps {
    source: ImageSource
    fit?: "contain" | "cover" | "fill"
  }
  export function Image(props: ImageProps): Element
}
