// The same page in the window and in the view of an MCP Apps host.
const pin = document.getElementById("pin");
const reading = document.getElementById("reading");
const history = document.getElementById("history");
const measure = webFront.cppFunction("measure");
const last = webFront.cppFunction("history");

function show([value, unit, sample]) {
    reading.textContent = `${value.toFixed(3)} ${unit} (sample ${sample})`;
    // The tool of the view alone: the last measures of the bench.
    last().then(([volts]) => { history.textContent = Array.from(volts, volt => volt.toFixed(3)).join(" ") }, report);
}

function report(error) {
    reading.textContent = error.message;
}

// A call made before the connection, or the host's answer to `ui/initialize`, is not made.
document.getElementById("again").addEventListener("click", () => webFront.ready.then(() => measure([Number(pin.value)])).then(show, report));

// In a view only: the measure the conversation asked for.
webFront.host?.on("input", input => { pin.value = input.pin; });
webFront.host?.on("result", result => {
    try {
        show(webFront.host.value("measure", result));
    } catch (error) {
        report(error);
    }
});
