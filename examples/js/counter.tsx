import { Column, Row, Text, Button, modifier, state, type State } from "vui"

function CountLabel({ title, count }: { title: string, count: State<number> }) {
    return <Text size={24}>{title + " · " + count.value}</Text>
}

function Counter({ title }: { title: string }) {
    const count = state<number>("count", 0)
    const card = modifier().width(256).clip(16).background(0xffffff).padding(20)
    const action = modifier().size({ width: 100, height: 40 })
    return (
        <Column gap={16} modifier={card}>
            <CountLabel title={title} count={count} />
            <Row gap={8}>
                <Button modifier={action} onClick={() => count.value--}>{title + " −"}</Button>
                <Button modifier={action} onClick={() => count.value++}>{title + " +"}</Button>
            </Row>
        </Column>
    )
}

export default function App() {
    return (
        <Column modifier={modifier().padding(32)} gap={24}>
            <Text size={32}>Two counters</Text>
            <Row gap={16}>
                <Counter key="first" title="First" />
                <Counter key="second" title="Second" />
            </Row>
        </Column>
    )
}
