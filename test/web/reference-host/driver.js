// Drives the reference host of the MCP Apps SDK as a person would, and reports to C++ (ReferenceHostTest.cpp) through
// the window's bridge. This page is also the application's window: it reads the same simulation with cppFunction.
(() => {
    "use strict";

    const report = (...words) => webFront.cppFunction("report")(words.join(" "));
    const history = async () => Array.from((await webFront.cppFunction("history")())[0]);

    async function waitFor(what, read, seconds = 30) {
        for (const end = Date.now() + seconds * 1000; Date.now() < end; await new Promise(resolve => setTimeout(resolve, 100))) {
            const value = await read();
            if (value)
                return value;
        }
        throw new Error(`Timed out waiting for ${what}`);
    }

    function expect(held, what) {
        if (!held)
            throw new Error(what);
    }

    /// Writes a controlled React field as typing would: React reads the value from the native setter and the input event.
    function type(field, value) {
        Object.getOwnPropertyDescriptor(Object.getPrototypeOf(field), "value").set.call(field, value);
        field.dispatchEvent(new Event("input", {bubbles: true}));
    }

    /// Reads or clicks the view, two frames away in another origin: probe.js of the sandbox page answers.
    function view(frame, command) {
        const origin = new URL(frame.src).origin;
        return new Promise((resolve, reject) => {
            const timer = setTimeout(() => settle(reject, new Error(`The sandbox does not answer ${command}`)), 2000);
            const listener = event => {
                if (event.source === frame.contentWindow && event.origin === origin && event.data?.webfrontProbe === "reply")
                    settle(resolve, event.data);
            };
            const settle = (done, value) => {
                clearTimeout(timer);
                window.removeEventListener("message", listener);
                done(value);
            };
            window.addEventListener("message", listener);
            frame.contentWindow.postMessage({webfrontProbe: command}, origin);
        });
    }

    async function run() {
        await webFront.ready;
        expect((await history()).length === 0, "The bench had measured before the host");

        const tools = await waitFor("the tools of the server", () => {
            const select = document.querySelector("select.toolSelect");
            return select?.options.length ? select : null;
        });
        const names = Array.from(tools.options, option => option.value);
        expect(names.join() === "measure", `The tools offered to the person are ${names.join()}`);

        const input = document.querySelector("textarea.toolInput");
        type(input, '{"pin": 3}');
        await new Promise(resolve => setTimeout(resolve, 0));
        document.querySelector("button[type=submit]").click();

        // The textual result, in the panel the host folds.
        const panel = await waitFor("the tool result", () => Array.from(document.querySelectorAll(".collapsiblePanel"))
            .find(element => element.textContent.includes("Tool Result")));
        panel.click();
        const result = JSON.parse(await waitFor("the unfolded result", () => panel.querySelector("pre")?.textContent));
        const {value, unit, sample} = result.structuredContent ?? {};
        expect(!result.isError && unit === "V" && value === 0.601 && sample === 1,
            `The result of the call is ${JSON.stringify(result)}`);
        expect(result.content?.[0]?.text.includes('"value":0.601,"unit":"V"'), "The text of the result lacks the measure");
        await report("textual result:", result.content[0].text);

        const frame = await waitFor("the frame of the view", () => document.querySelector(".appIframePanel iframe[src]"));
        const reading = expected => waitFor(`the view to show ${expected}`, async () => {
            const shown = await view(frame, "read").catch(() => null);
            return shown?.reading === expected ? shown : null;
        });
        await reading("0.601 V (sample 1)");
        await waitFor("the window to hold the same measure", async () => (await history()).join() === "0.601");
        await report("view and window show the measure of the conversation");

        await view(frame, "click");
        await reading("0.602 V (sample 2)");
        await waitFor("the view to show the history", async () => (await view(frame, "read")).history === "0.601 0.602");
        const measures = await history();
        expect(measures.join() === "0.601,0.602", `The window holds ${measures.join()}`);
        await report("the button of the view measured on the same bench");
    }

    run().then(() => webFront.cppFunction("finished")(true, ""),
        error => webFront.cppFunction("finished")(false, `${error.message}\n${document.body.innerText.slice(0, 2000)}`));
})();
