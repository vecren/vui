import { Button, Column, Text, modifier, state } from "vui"
import { FileChooser } from "vui/file-chooser"

export default function App() {
    const status = state("No files selected")
    const pending = state(false)
    return <Column gap={16} modifier={modifier().width("fill").padding(24)}>
        <FileChooser title="Choose files" multiple onResult={(uris, error) => {
            pending.value = false
            status.value = error === null ? uris.join("\n") : error
        }}>
            {launch => <Button enabled={!pending.value} onClick={() => {
                pending.value = true
                if (!launch()) pending.value = false
            }}>Choose files</Button>}
        </FileChooser>
        <Text>{pending.value ? "Waiting for selection…" : status.value}</Text>
    </Column>
}
