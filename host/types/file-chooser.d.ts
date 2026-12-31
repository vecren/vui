declare module "vui/file-chooser" {
  import type { Element } from "vui"

  export type FileChooserError = "unavailable" | "unsupported" | "invalidArgument" | "busy" | "cancelled" | "failed"

  export function FileChooser(props: {
    mode?: "open" | "directory" | "save"
    title?: string
    multiple?: boolean
    acceptLabel?: string
    onResult: (uris: string[], error: FileChooserError | null) => void
    /** launch returns false if a request is pending or this instance has unmounted. */
    children: (launch: () => boolean) => Element
  }): Element
}
