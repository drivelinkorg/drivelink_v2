// Helper prelude for use_figma calls that build DriveLink screens from the G2
// design system in the design file 49NRHfKe8rOoVlloLLCqLh.
//
// Paste this whole file at the top of a use_figma script, set PAGE_ID, then write
// the build code below it. use_figma runs one script per call and keeps nothing
// between calls, so every call that builds needs the prelude again. Calls that
// only read (get_metadata, get_screenshot, export_tokens.js) don't need it.
//
// Pages: G2 Design system 2:4, Screens – Local 2:5, Screens – Remote 2:6,
// Custom panels 2:7. Components and icons live on G2; instances work from any page.
const PAGE_ID = "2:5";
const page = await figma.getNodeByIdAsync(PAGE_ID); await figma.setCurrentPageAsync(page);
const g2 = await figma.getNodeByIdAsync("2:4");

// Variables by name (collections Primitives, Color, Size, Type): V("space/12"), val("radius/md").
const VM={}; for (const v of await figma.variables.getLocalVariablesAsync()) VM[v.name]=v;
const V=n=>{const v=VM[n]; if(!v) throw new Error("no var "+n); return v;};
const val=n=>{const v=V(n); return v.valuesByMode[Object.keys(v.valuesByMode)[0]];};
// Text and effect styles by name (Body/Default, Title/Section, Mono/Small, Elevation/Popup ...).
const TS={}; for (const s of await figma.getLocalTextStylesAsync()) TS[s.name]=s.id;
const ES={}; for (const s of await figma.getLocalEffectStylesAsync()) ES[s.name]=s.id;
for (const st of ["Regular","Medium","Semi Bold"]) await figma.loadFontAsync({family:"Inter",style:st});
await figma.loadFontAsync({family:"JetBrains Mono",style:"Regular"});

// Paints bound to colour variables: fill(node, "color/bg/surface"), stroke(node, "color/border/default").
const paint=(n,op)=>{const p=figma.variables.setBoundVariableForPaint({type:"SOLID",color:{r:.5,g:.5,b:.5}},"color",V(n)); return op==null?p:{...p,opacity:op};};
const fill=(nd,n,op)=>{nd.fills=n?[paint(n,op)]:[];return nd;};
const stroke=(nd,n,w="border/width",align="INSIDE",op)=>{ if(!n){nd.strokes=[];return nd;} nd.strokes=[paint(n,op)]; nd.strokeAlign=align; try{nd.setBoundVariable("strokeWeight",V(w));}catch(e){nd.strokeWeight=val(w);} return nd;};

// Spacing, radius and size bound to variables: pad(frame, 12, 0) uses space/12 and space/0.
const sp=(nd,k,n)=>nd.setBoundVariable(k,V(n));
const pad=(nd,h,v)=>{sp(nd,"paddingLeft","space/"+h);sp(nd,"paddingRight","space/"+h);sp(nd,"paddingTop","space/"+v);sp(nd,"paddingBottom","space/"+v);};
const gap=(nd,g)=>sp(nd,"itemSpacing","space/"+g);
const rad=(nd,r)=>{for(const k of ["topLeftRadius","topRightRadius","bottomLeftRadius","bottomRightRadius"]) sp(nd,k,"radius/"+r);};
// fixH(frame, "size/control") fixes an auto-layout frame's height to a size variable, either direction.
const fixH=(nd,n)=>{nd.layoutSizingVertical="FIXED"; nd.resize(nd.width,val(n)); sp(nd,"height",n);};

// Text with a style and a colour variable; trunc() makes it one line with an ellipsis.
const txt=(ch,st,col)=>{const t=figma.createText(); t.textStyleId=TS[st]; t.characters=ch; fill(t,col); t.name=ch.length<28?ch:"text"; return t;};
const trunc=t=>{t.textAutoResize="TRUNCATE"; t.textTruncation="ENDING"; t.maxLines=1;};

// Auto-layout frame with no fill. An empty one is 100x100, so spacer() sets 1 px on the cross axis.
const AL=(dir,name)=>{const f=figma.createAutoLayout(dir); f.name=name; f.fills=[]; return f;};
const spacer=row=>{const s=AL("HORIZONTAL","spacer"); row.appendChild(s); s.layoutGrow=1; if(row.layoutMode==="HORIZONTAL"){s.layoutSizingVertical="FIXED"; s.resize(s.width,1);} return s;};
// add(parent, child, fillH, fillV) appends and optionally makes the child fill its parent.
const add=(p,c,fh,fv)=>{p.appendChild(c); if(fh) c.layoutSizingHorizontal="FILL"; if(fv) c.layoutSizingVertical="FILL"; return c;};

// Icons: icon("power", "color/state/armed", 20).
const ICON={}; for (const c of g2.findAll(n=>n.type==="COMPONENT"&&n.name.startsWith("Icon/"))) ICON[c.name.slice(5)]=c;
const icon=(nm,col,size=16)=>{const c=ICON[nm]; if(!c) throw new Error("no icon "+nm); const i=c.createInstance(); i.name="icon"; if(col) i.children[0].strokes=[paint(col)]; if(size!==16) i.rescale(size/16); return i;};

// Component instances: inst("Button","Style=Primary, State=Default"); setP(i,{Label:"Save"}).
// comp() is for single components such as Menu, NavRail and Tooltip.
const SET=n=>{const s=g2.findOne(x=>x.type==="COMPONENT_SET"&&x.name===n); if(!s) throw new Error("no set "+n); return s;};
const inst=(set,variant)=>{const c=SET(set).children.find(c=>c.name===variant); if(!c) throw new Error(set+": no "+variant); return c.createInstance();};
const comp=n=>{const c=g2.findOne(x=>x.type==="COMPONENT"&&x.parent.type!=="COMPONENT_SET"&&x.name===n); if(!c) throw new Error("no component "+n); return c;};
const setP=(i,o)=>{const ks=Object.keys(i.componentProperties), m={}; for(const [n,v] of Object.entries(o)){const k=ks.find(k=>k.split("#")[0]===n); if(!k) throw new Error(i.name+": no property "+n+" (has "+ks.map(k=>k.split("#")[0]).join(", ")+")"); m[k]=v;} i.setProperties(m);};

// Light or Dark on a frame: await mode(frame, "Light").
const mode=async(nd,name)=>{for (const c of await figma.variables.getLocalVariableCollectionsAsync()){const m=c.modes.find(m=>m.name===name); if(m){nd.setExplicitVariableModeForCollection(c,m.modeId); return nd;}} throw new Error("no mode "+name);};
