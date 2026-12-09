// The same page in the window and in the view of an MCP Apps host.
const pin = document.getElementById("pin");
const reading = document.getElementById("reading");
const measure = webFront.cppFunction("measure");

function show([value, unit, sample]) {
    reading.textContent = `${value.toFixed(3)} ${unit} (sample ${sample})`;
}

function report(error) {
    reading.textContent = error.message;
}

document.getElementById("again").addEventListener("click", () => measure([Number(pin.value)]).then(show, report));

// In a view only: the measure the conversation asked for.
webFront.host?.on("input", input => { pin.value = input.pin; });
webFront.host?.on("result", result => {
    try {
        show(webFront.host.value("measure", result));
    } catch (error) {
        report(error);
    }
});
