declare module "vui" {
  export interface TextFieldStateOptions {
    multiline?: boolean
    /** A secure state is single-line and retains no undo history. */
    secure?: boolean
    historyLimit?: number
    /** Maximum UTF-16 length of the committed text. Zero leaves it unbounded. */
    maxLength?: number
  }

  /** Offsets use JavaScript UTF-16 units and must fall on grapheme boundaries. */
  export interface TextSelection {
    readonly anchor: number
    readonly cursor: number
  }

  export interface TextFieldState {
    readonly __vuiTextFieldState: unique symbol
    text: string
    selection: TextSelection
    readonly composing: boolean
    /** Returns false if no active field can receive focus. */
    requestFocus(): boolean
    selectAll(): void
  }

  /** Keep the returned state in remember or in the owner of the draft. */
  export function createTextFieldState(initial?: string, options?: TextFieldStateOptions): TextFieldState

  /** Choose one available command before closing the modal menu. */
  export interface TextFieldMenu {
    readonly x: number
    readonly y: number
    /** Use with a clipboard button. Absent for secure fields and empty selections. */
    readonly copyText?: string
    /** Call only from a successful clipboard write receipt. */
    readonly cutAfterCopy?: () => boolean
    readonly paste?: () => boolean
    readonly selectAll?: () => boolean
  }

  export interface TextFieldInputProps extends InputProps {
    onEditMenu?: (menu: TextFieldMenu) => void
    state: TextFieldState
    placeholder?: string
    label?: string
    readOnly?: boolean
    minLines?: number
    maxLines?: number
    selectAllOnFocus?: boolean
    blurOnSubmit?: boolean
    /** Leave Escape to an ancestor when there is no active IME composition. */
    propagateEscape?: boolean
    /** Display a secure field without changing its input, copy or history policies. */
    revealPassword?: boolean
    /** User edits only. Programmatic writes to state.text do not call this handler. */
    onChange?: (text: string) => void
    /** In multiline fields this enables Enter to submit and Shift+Enter to insert a newline. */
    onSubmit?: () => void
  }
  export interface TextFieldProps extends RootProps, TextFieldInputProps {
    family?: string
    size?: number
    /** Logical line height for both layout and the minLines/maxLines viewport. */
    lineHeight?: number
    color?: number
    placeholderColor?: number
    caretColor?: number
  }
  export function TextField(props: TextFieldProps): Element
}
