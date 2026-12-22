import {
    Button, Column, Popup, PopupHost, Row, RowItem, ScrollView, Text, createNodeRef, modifier, remember, state
} from "vui"

const models = [
    { name: "Ash", provider: "North", deployment: "Paris", color: 0x667085 },
    { name: "Reed", provider: "Delta", deployment: "Osaka", color: 0x15806c },
    { name: "Pine", provider: "North", deployment: "Dublin", color: 0x25704d },
    { name: "Moss", provider: "Delta", deployment: "London", color: 0x778635 },
    { name: "Iris", provider: "Atlas", deployment: "Taipei", color: 0x7553ad },
    { name: "Elm", provider: "Meridian Cloud Services", deployment: "North America West production cluster", color: 0x885233 },
]

function ModelItem({ title, color, checked, onSelect }: {
    title: string; color: number; checked: boolean; onSelect: () => void
}) {
    return <Button label={title} role="menuitem" modifier={modifier().width("fill").height(36)} onClick={onSelect} radius={6}
        background={0xffffff} hoveredBackground={0xf0f3fc} focusedBackground={0xe6ecfc} pressedBackground={0xd7e2fa}>
        <Row gap={8} align="center" modifier={modifier().width("fill").height("fill").padding({ horizontal: 10 })}>
            <Row modifier={modifier().width(10).height(10).background(color, 5)} />
            <RowItem weight={1}>
                <Text size={14} maxLines={1} wrap={false} overflow="ellipsis">{title}</Text>
            </RowItem>
            <Row modifier={modifier().width(16)} arrangement="center">
                {checked && <Text color={0x3156be}>✓</Text>}
            </Row>
        </Row>
    </Button>
}

export default function App() {
    const anchor = remember([], createNodeRef)
    const open = state(false)
    const selected = state(models[0].name)
    const detail = state(0)
    const close = () => { open.value = false }
    const trigger = modifier().height(36).padding(8)
    const panel = modifier()
        .width({ min: 160, max: 360, prefer: "max-content" })
        .shadow({ color: 0x222233, alpha: 0.16, blur: 10, radius: 10 })
        .background(0xffffff, 10)
        .padding(6)

    return <PopupHost>
        <Column modifier={modifier().width("fill").height("fill").padding(20)} gap={12}>
            <Text size={24}>Model picker</Text>
            <Text>{"Selected: " + selected.value}</Text>
            <Button modifier={trigger} background={0xffffff} focusedBackground={0xe6ecfc} pressedBackground={0xd7e2fa}
                onClick={() => { detail.value = (detail.value + 1) % 3 }}>
                {detail.value === 0 ? "Show providers" : detail.value === 1 ? "Show deployments" : "Names only"}
            </Button>
            <Button nodeRef={anchor} modifier={trigger} background={0xd7e2fa} focusedBackground={0xc5d7ff}
                pressedBackground={0xb3caff} onClick={() => open.value = true}>Select model</Button>
            {open.value && <Popup placement={{ kind: "anchor", anchor, gap: 6 }} inset={12} focusFirst onDismiss={close}>
                <Column role="menu" modifier={panel}>
                    <ScrollView modifier={modifier().width("fill").height({ max: 144 })}>
                        <Column modifier={modifier().width("fill")}>
                            {models.map(model => {
                                const title = model.name + (detail.value >= 1 ? " · " + model.provider : "") +
                                    (detail.value >= 2 ? " · " + model.deployment : "")
                                return <ModelItem key={model.name} title={title} color={model.color}
                                    checked={selected.value === model.name}
                                    onSelect={() => { selected.value = model.name; close() }} />
                            })}
                        </Column>
                    </ScrollView>
                </Column>
            </Popup>}
        </Column>
    </PopupHost>
}
