import {
    Button, Column, ColumnItem, Popup, PopupHost, Row, RowItem, ScrollView, Text, TextField,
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
        <Column modifier={modifier().width("fill").height("fill").padding(20)} gap={14}>
            <Row modifier={modifier().width("fill")} align="center">
                <RowItem weight={1}><Text size={24}>Notes</Text></RowItem>
                <Button nodeRef={anchor} modifier={modifier().width(100).height(36)}
                    onClick={() => menu.value = true}>Actions</Button>
            </Row>
            <Row modifier={modifier().width("fill")} align="center" gap={10}>
                <RowItem weight={1}>
                    <TextField state={draft} placeholder="New note" onSubmit={add}
                        modifier={modifier().height(40).background(0xffffff, 8)
                            .border(1, 0xc6c6ce, 8).padding({ horizontal: 12 })} />
                </RowItem>
                <Button modifier={modifier().width(80).height(40)} enabled={!!draft.text.trim()} onClick={add}>Add</Button>
            </Row>
            <ColumnItem weight={1}>
                <ScrollView state={scroll} modifier={modifier().width("fill")}>
                    <Column modifier={modifier().width("fill")} gap={8}>
                        {notes.value.map(note =>
                            <Row key={note.id} modifier={modifier().width("fill").background(0xffffff, 8).padding(14)}>
                                <RowItem weight={1}><Text size={16}>{note.text}</Text></RowItem>
                            </Row>)}
                        {!notes.value.length && <Text>No notes yet</Text>}
                    </Column>
                </ScrollView>
            </ColumnItem>
            {menu.value && <Popup placement={{ kind: "anchor", anchor, side: "belowEnd", gap: 6 }} onDismiss={close} focusFirst>
                <Column role="menu" gap={4}
                    modifier={modifier().width(164).shadow({ color: 0x222233, alpha: 0.2, blur: 10, radius: 10 })
                        .background(0xffffff, 10).padding(6)}>
                    <Button role="menuitem" modifier={modifier().width("fill").height(36)} enabled={scroll.canScrollBackward}
                        onClick={() => { close(); scroll.animateScrollTo(0) }}>Newest note</Button>
                    <Button role="menuitem" modifier={modifier().width("fill").height(36)} enabled={!!notes.value.length}
                        onClick={() => { close(); notes.value = [] }}>Clear notes</Button>
                </Column>
            </Popup>}
        </Column>
    </PopupHost>
}
