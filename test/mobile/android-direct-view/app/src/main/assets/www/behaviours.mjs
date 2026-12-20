// The page of the web behaviours test: it asks for what a browser gives, tells C++ before each step that waits for the user (the script that
// drives the emulator acts when it reads the step), and tells what it got. It waits for a tap where the engine wants a user gesture.
await webFront.ready;
const report = webFront.cppFunction('report');
const tell = (name, value) => report(name, String(value));
const tap = () => new Promise(resolve => document.addEventListener('click', resolve, { once: true }));

await tell('insets', `${window.innerHeight}/${screen.height}`);

// What the device keeps: refused, and the page's own promises say so.
try { await navigator.mediaDevices.getUserMedia({ audio: true }); await tell('microphone', 'granted'); }
catch (error) { await tell('microphone', error.name); }
await new Promise(done => navigator.geolocation.getCurrentPosition(() => done(tell('position', 'granted')), error => done(tell('position', `code${error.code}`))));

// The service the view does not have answers with a reason.
try { await webFront.cppFunction('webfront.services.window.features')(); await tell('windowService', 'answered'); }
catch (error) { await tell('windowService', error.message); }

// Dialogs: each one blocks the page, so C++ is told first and the script answers the box from outside.
await tell('alert', 'open');
alert('hello');
await tell('alertDone', 'true');
await tell('confirmOk', 'open');
await tell('confirmOkResult', confirm('keep?'));
await tell('confirmCancel', 'open');
await tell('confirmCancelResult', confirm('drop?'));
await tell('promptOk', 'open');
await tell('promptOkResult', prompt('name?', 'dflt'));
await tell('promptCancel', 'open');
await tell('promptCancelResult', prompt('again?', 'x'));

// The way back: the history of the page first, then the application.
// The engine skips the entries a page made without a gesture of the user, as a browser does: the page makes them after a tap.
await tell('history', 'tap');
await tap();
history.pushState(1, '');
history.pushState(2, '');
const popped = [];
addEventListener('popstate', event => popped.push(event.state));
await tell('back', 'waiting');
await new Promise(done => { const check = setInterval(() => { if (popped.length >= 2) { clearInterval(check); done(); } }, 100); });
await tell('backInPage', popped.join('>'));

// The file chooser, opened by a tap (the engine wants a user gesture); the script cancels it from outside.
await tell('chooser', 'tap');
await tap();
const fileInput = document.getElementById('file');
const cancelled = new Promise(done => fileInput.addEventListener('cancel', () => done('cancelled')));
fileInput.click();
await tell('chooserResult', await cancelled);

// A download of the application's own resource, then one that is not readable.
await tell('download', 'tap');
await tap();
const link = document.createElement('a');
link.href = '/payload.txt';
link.download = 'saved.txt';
document.body.append(link);
link.click();
await new Promise(done => setTimeout(done, 3000));
await tell('blobDownload', 'tap');
await tap();
const blob = document.createElement('a');
blob.href = URL.createObjectURL(new Blob(['from a blob']));
blob.download = 'blob.txt';
document.body.append(blob);
blob.click();
await new Promise(done => setTimeout(done, 1500));

// The keyboard: a field takes the focus and the page keeps clear of it.
await tell('keyboard', 'tap');
await tap();
const before = window.innerHeight;
document.getElementById('text').focus();
await new Promise(done => setTimeout(done, 2500));
await tell('keyboardResult', `${before}>${window.innerHeight}`);
document.getElementById('text').blur();

// beforeunload: a page that holds unsaved work asks, and the user stays.
addEventListener('beforeunload', event => { event.preventDefault(); event.returnValue = ''; });
await tell('beforeUnload', 'tap');
await tap();
location.href = '/behaviours.html?left';
await new Promise(done => setTimeout(done, 2500));
await tell('stayed', location.search === '' ? 'true' : 'false');
await tell('done', 'true');
