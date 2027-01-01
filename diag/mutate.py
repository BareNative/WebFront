import sys
p='test/web/WebView2Surface.cpp'; s=open(p,encoding='utf-8',newline='').read(); k=sys.argv[1]
a="window.ticks=0;document.getElementById('go').onclick=()=>{window.clicks++};window.received"; assert s.count(a)==1
if k=='2': s=s.replace(a,a.replace("{window.clicks++}","{setTimeout(()=>window.clicks++,2000)}"))
if k=='3':
    b='PostMessageW(top, WM_LBUTTONUP, 0, MAKELPARAM(bx, by));\n        window->pumpFor(300ms);\n'.replace('\n','\r\n' if '\r\n' in s else '\n')
    assert s.count(b)==1; s=s.replace(b,b.split(');',1)[1].lstrip('\r\n'))
open(p,'w',encoding='utf-8',newline='').write(s)
