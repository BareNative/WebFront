// The page of the lifecycle test: it names itself to the application with an identifier of its own that its DOM storage keeps, says hello at
// each load and holds a call of the application that never ends.
window.neverAnswers = () => new Promise(() => { });
window.echoLoad = value => value;
let id = localStorage.getItem('appId');
if (!id) {
    id = Array.from(crypto.getRandomValues(new Uint8Array(8)), byte => byte.toString(16).padStart(2, '0')).join('');
    localStorage.setItem('appId', id);
}
await webFront.ready;
await webFront.cppFunction('hello')(id);
