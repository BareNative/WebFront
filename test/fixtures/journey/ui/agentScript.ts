// Uses the declarations of the tools that the application's MCP offers to a script (ADR-032, #945, JourneyMcpDeclarations):
// wf check verifies that a script is checked against what each tool takes and gives, and that every form of the value
// contract is declared.
export async function sweep(): Promise<number> {
    const ready: {value: boolean} = await tools.is_ready();
    const label: {value: string} = await tools.name();
    const pins: {value: number[]} = await tools.pins();
    const reading = await tools.measure({pin: 3, label: label.value, average: ready.value, ranges: [{low: 0, high: 5}]});
    const [first] = reading.history;
    const best: number = reading.range.high - reading.range.low + (reading.samples ?? 0) + (first ?? 0) + pins.value.length;
    const settings = await tools.settings({prefix: 'bench.'});
    const extra: string | number | boolean | undefined = settings.values['speed'];
    await tools.reset();
    await tools.legacy({what: 'everything'});
    return extra === undefined ? best : best + 1;
}

// @ts-expect-error: the pin is a number.
export const wrongPin = tools.measure({pin: '3', label: 'a', average: false, ranges: []});
// @ts-expect-error: a required member is missing.
export const missing = tools.measure({pin: 3});
// @ts-expect-error: a tool that takes nothing takes no argument.
export const noArgument = tools.reset({force: true});
// @ts-expect-error: a tool of a view alone is not declared.
export const hidden = tools.view_only;
// @ts-expect-error: the result is an object, not the bare value.
export const bare: boolean = tools.is_ready();
