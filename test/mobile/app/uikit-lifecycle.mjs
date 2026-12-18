// The page of the lifecycle test: it says hello to the application each time it loads, and holds a call of the application that never ends.
window.neverAnswers = () => new Promise(() => { });
window.echoLoad = value => value;
await webFront.ready;
await webFront.cppFunction('hello')();
