// The page of the SwiftUI application: it calls C++, then counts the calls of C++ in a state that a new page would lose.
let calls = 0;
window.again = () => ++calls;
await webFront.ready;
const answer = await webFront.cppFunction("twice")(21);
document.getElementById("answer").textContent = answer;
await webFront.cppFunction("report")(String(answer));
