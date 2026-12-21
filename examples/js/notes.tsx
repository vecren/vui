import {
    Button, Column, Popup, PopupHost, Row, ScrollView, Text, TextField,
    createNodeRef, createScrollState, createTextFieldState, modifier, remember, state
} from "vui"

export default function App() {
    const draft = remember([], () => createTextFieldState("", { maxLength: 240 }))
    const scroll = remember([], createScrollState)
    const anchor = remember([], createNodeRef)
    const menu = state(false)
    const notes = state([
        { id: 2, text: "Press Enter to add a note." },
        { id: 1, text: "Use Actions to return to the newest note." },
    ])

    const add = () => {
        const text = draft.text.trim()
        if (!text) return
        const id = (notes.value[0]?.id ?? 0) + 1
        notes.value = [{ id, text }, ...notes.value]
        draft.text = ""
        scroll.scrollTo(0)
        draft.requestFocus()
    }
    const close = () => { menu.value = false }

    return <PopupHost>
        <Column fillWidth fillHeight gap={14} padding={20}>
            <Row fillWidth crossAxisAlignment="center">
                <Text weight={1} size={24}>Notes</Text>
                <Button nodeRef={anchor} width={100} height={36} onClick={() => menu.value = true}>Actions</Button>
            </Row>
            <Row fillWidth crossAxisAlignment="center" gap={10}>
                <TextField state={draft} weight={1} height={40} placeholder="New note" onSubmit={add}
                    modifier={modifier().background(0xffffff, 8).border(1, 0xc6c6ce, 8).padding({ horizontal: 12 })} />
                <Button width={80} height={40} enabled={!!draft.text.trim()} onClick={add}>Add</Button>
            </Row>
            <ScrollView state={scroll} weight={1} fillWidth>
                <Column fillWidth gap={8}>
                    {notes.value.map(note =>
                        <Row key={note.id} fillWidth modifier={modifier().background(0xffffff, 8).padding(14)}>
                            <Text weight={1} size={16}>{note.text}</Text>
                        </Row>)}
                    {!notes.value.length && <Text>No notes yet</Text>}
                </Column>
            </ScrollView>
            {menu.value && <Popup anchor={anchor} placement="belowEnd" anchorGap={6} onDismiss={close} focusFirst>
                <Column role="menu" width={164} gap={4}
                    modifier={modifier().shadow({ color: 0x222233, alpha: 0.2, blur: 10, radius: 10 })
                        .background(0xffffff, 10).padding(6)}>
                    <Button role="menuitem" fillWidth height={36} enabled={scroll.canScrollBackward}
                        onClick={() => { close(); scroll.animateScrollTo(0) }}>Newest note</Button>
                    <Button role="menuitem" fillWidth height={36} enabled={!!notes.value.length}
                        onClick={() => { close(); notes.value = [] }}>Clear notes</Button>
                </Column>
            </Popup>}
        </Column>
    </PopupHost>
}
