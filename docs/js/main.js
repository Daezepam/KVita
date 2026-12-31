(function(){
var EN={
 "h1":"Kick on your PS Vita",
 "lead":"A free homebrew client: live streams up to 720p, VODs, real-time chat with emotes and a podcast mode.",
 "cta":"Download KVita.vpk","code":"Source on GitHub",
 "facts":"Version 1.3.0 · 3.4 MB · Unofficial, not affiliated with Kick or Sony",
 "n1":"See it","n2":"Features","n3":"Controls","n4":"Install","n5":"FAQ","m1":"Download",
 "s.h":"How it looks on the console","s.p":"Screenshots of KVita on a PS Vita, at the exact size of its screen: 960 × 544.",
 "s1.h":"The stream, with its chat beside it","s1.p":"Video runs on the console's hardware decoder, up to 720p at 60 fps. Chat arrives in real time, with colours, badges and emotes. <span class=\"key\"><svg class=\"g\" aria-hidden=\"true\"><use href=\"#g-sq\"/></svg></span> hides it when you want the whole screen.",
 "s2.h":"Type without leaving the stream","s2.p":"Its own keyboard, QWERTY with Ñ and accents, and an emote page with channel, global and emoji sets. If Kick rejects your message for slow mode or followers-only, KVita tells you why.",
 "s3.h":"What you missed, with thumbnails","s3.p":"When a channel is offline, <span class=\"key\"><svg class=\"g\" aria-hidden=\"true\"><use href=\"#g-tri\"/></svg></span> opens its saved videos with thumbnail, length and views. Skip one minute or five at a time; the video reloads once when you let go.",
 "s4.h":"Podcast mode, with the screen at rest","s4.p":"Audio only, with a dark screensaver that is kind to the OLED screen. <span class=\"key\">START</span> sets a 15, 30, 60 or 90 minute timer for falling asleep listening.",
 "s5.h":"Predictions and drops with your account","s5.p":"Link your Kick account to see and bet on channel predictions, follow and claim drops, and load the channels you follow into Favourites.",
 "s6.h":"Your way","s6.p":"Dark or light theme, five accent colours, seven languages and the quality you prefer: 360p, 480p or 720p.",
 "f.h":"What's inside","f.g1":"Watching","f.1":"Live streams","f.1d":"Also 360p and 480p, with a quick switch in every stream.","f.2v":"±1 and ±5 min","f.2d":"A channel's saved videos, with thumbnails and views.","f.3":"Podcast mode","f.3v":"audio only","f.3d":"With a screensaver and optional chat.","f.4":"Sleep timer","f.4d":"Stops the stream when it runs out.",
 "f.g2":"Chat","f.5":"Real-time chat","f.5v":"included","f.5d":"Colours, badges and your mentions highlighted.","f.6v":"3 pages","f.6d":"Channel, global and emoji.","f.7":"Own keyboard","f.7v":"with Ñ","f.7d":"Hold a vowel half a second for its accent.",
 "f.g3":"With your account, if you like","f.8":"Write in chat","f.8v":"optional","f.8d":"Watching and reading work without an account.","f.9v":"claim","f.9d":"Progress for each campaign.","f.10":"Predictions","f.10v":"bet","f.10d":"With the channel's points.",
 "f.g4":"In the app","f.11":"Favourites","f.11v":"live first","f.11d":"List or grid, and a notice when one goes live.","f.12":"Touch and rear panel","f.12d":"Tap to open, swipe to move.","f.13":"Languages","f.13d":"Spanish, English, Portuguese, French, German, Italian and Russian.",
 "f.p":"Everything fits on a memory card: favourites, history, settings and cache live in <b>ux0:data/kvita/</b>.","f.c1":"Favourites as a grid, light theme.","f.c2":"Search: <svg class=\"g\" aria-hidden=\"true\"><use href=\"#g-tri\"/></svg> adds the channel to Favourites.",
 "c.h":"Press a button","c.p":"Pick a screen and press: here you see what each button does in KVita.","c.t1":"Favourites","c.t2":"Live","c.t3":"Saved video","c.t4":"Keyboard","c.g1":"Buttons","c.g2":"Triggers","c.g3":"D-pad","c.g4":"Rear panel","c.g5":"Centre","c.all":"See every control in a table",
 "i.h":"Install: five minutes","i.p":"You need a PS Vita or PS TV with HENkaku or Ensō and VitaShell. If you already run homebrew, all that's missing is the VPK.","i.c":"How it looks in your LiveArea.",
 "i.g1":"On the console","i.v1":"required","i.g2":"Download","i.r2":"Or via PSVitaAlive","i.v2":"store","i.g3":"Install","i.r3":"Copy the VPK over USB or FTP","i.r4":"Open it in VitaShell with <svg class=\"g\" aria-hidden=\"true\"><use href=\"#g-x\"/></svg>","i.r5":"Link your account (optional)","i.t":"KVita in your LiveArea","i.tv":"about 5 min",
 "q.h":"Questions",
 "q1.t":"Account","q1.q":"Do I need a Kick account?","q1.a":"<p>Not to watch streams and VODs or read chat. An account is only needed to write, for drops and for predictions.</p><p>To link it: SELECT (Settings) → Kick account. The Vita shows an address and a QR code; open it from your PC or phone on the same Wi-Fi and paste your <b>session_token</b> from kick.com.</p>",
 "q2.t":"Security","q2.q":"Is linking my account safe?","q2.a":"<p>The token gives access to your account and is stored unencrypted in <b>ux0:data/kvita/account.json</b>. The linking page travels unencrypted over your local network: only use it on a Wi-Fi you trust.</p><p>If you think it leaked, log out on kick.com and it stops working at once. To remove it from the Vita: Settings → Log out.</p>",
 "q3.t":"Official?","q3.q":"Is this an official Kick app?","q3.a":"<p>No. KVita is a fan-made project for illustrative and educational purposes. It is not affiliated with, endorsed or sponsored by Kick or Sony.</p><p>It uses undocumented APIs that may change at any time, and account features use your browser session, which Kick does not officially offer. Use it at your own risk: Kick could limit accounts that use unofficial clients.</p>",
 "q4.t":"Price","q4.q":"How much does it cost?","q4.a":"<p>Nothing. It is free, with no ads or donations, and collects no one's data. The code is on GitHub under the MIT licence.</p>",
 "q5.t":"Bugs","q5.q":"I found a bug. What now?","q5.a":"<p>Open a report on <a href=\"https://github.com/Daezepam/KVita/issues\">GitHub Issues</a> and say what you were watching. The debug log is off by default; if you turn it on, check it before sharing.</p><p>Never share a <b>.psp2dmp</b> dump: it is a copy of memory and may contain your session.</p>",
 "ft.h1":"Code","ft.p1":"MIT licence. FFmpeg under LGPL 2.1.","ft.h2":"Reports","ft.p2":"Made with the help of Claude (Anthropic) and tested on a real PS Vita.",
 "ft.l1":"KVita is an unofficial fan-made project. It is not affiliated with, endorsed or sponsored by Kick or Sony. \"Kick\" is a trademark of its owner; \"PS Vita\" is a trademark of Sony Interactive Entertainment.",
 "ft.l2":"Built on KickVita, Vita IPTV, QR Code generator, FFmpeg, vita2d and the VitaSDK. Montserrat typeface (SIL OFL). Software provided as is, without warranty."
};
var ES={};document.querySelectorAll('[data-i18n]').forEach(function(el){ES[el.getAttribute('data-i18n')]=el.innerHTML;});

/* controls data, from the README */
var C={
 fav:{img:'img/favoritos.png',alt:['Pantalla de Favoritos','Favourites screen'],b:{
  x:['Ver el canal','Open the channel'],tri:['Quitar de favoritos (en resultados: añadir)','Remove from favourites (in results: add)'],
  sq:['Buscar canal','Search channels'],o:['Volver','Back'],l:['Lista ↔ cuadrícula','List ↔ grid'],r:['Actualizar','Refresh'],
  ud:['Mover la selección','Move the selection'],lr:['Mover en la cuadrícula','Move across the grid'],
  l2:['Subir 3','Up 3'],r2:['Bajar 3','Down 3'],sel:['Ajustes','Settings'],start:null}},
 live:{img:'img/directo.png',alt:['Directo con chat','Live stream with chat'],b:{
  x:['Pausa / reanudar (o toca el video)','Pause / resume (or tap the video)'],sq:['Mostrar / ocultar el chat','Show / hide chat'],
  tri:['Modo podcast / volver al video','Podcast mode / back to video'],r:['Escribir en el chat (con cuenta)','Write in chat (with account)'],
  l:['Panel de predicción','Prediction panel'],sel:['Calidad: 360p → 480p → 720p','Quality: 360p → 480p → 720p'],
  start:['Temporizador: 15 → 30 → 60 → 90 min','Sleep timer: 15 → 30 → 60 → 90 min'],o:['Volver','Back'],
  l2:['Mostrar / ocultar el chat','Show / hide chat'],r2:['Escribir en el chat','Write in chat'],
  ud:['En predicción: elegir opción','In predictions: pick an option'],lr:['En predicción: cantidad','In predictions: amount']}},
 vod:{img:'img/vods.png',alt:['Lista de videos guardados','Saved videos list'],b:{
  lr:['Saltar ±1 minuto','Skip ±1 minute'],l2:['Atrás 1 minuto','Back 1 minute'],r2:['Adelante 1 minuto','Forward 1 minute'],
  l:['Atrás 5 minutos','Back 5 minutes'],r:['Adelante 5 minutos','Forward 5 minutes'],tri:['Modo podcast','Podcast mode'],
  sel:['Calidad','Quality'],o:['Volver a la lista de videos','Back to the video list'],x:['En la lista: ver el video','In the list: play the video'],
  ud:['En la lista: mover la selección','In the list: move the selection'],sq:null,start:null}},
 kb:{img:'img/teclado.png',alt:['Teclado con emotes','Keyboard with emotes'],b:{
  ud:['Elegir tecla','Pick a key'],lr:['Elegir tecla','Pick a key'],x:['Escribir (mantén una vocal para el acento)','Type (hold a vowel for its accent)'],
  sq:['Borrar','Delete'],tri:['Espacio','Space'],l:['Mayúsculas','Shift'],r:['Letras ↔ números y símbolos','Letters ↔ numbers and symbols'],
  sel:['Emotes (en el chat)','Emotes (in chat)'],start:['Enviar / buscar','Send / search'],o:['Cerrar','Close'],l2:null,r2:null}}
};
var SV=function(k){return '<svg class="g" aria-hidden="true"><use href="#g-'+k+'"/></svg>';};
var NAMES={x:SV('x'),tri:SV('tri'),sq:SV('sq'),o:SV('o'),l:'L',r:'R',ud:'↑↓',lr:'←→',l2:'L2',r2:'R2',sel:'SELECT',start:'START'};
var lang='es',scr='fav',last='x';
try{var s=localStorage.getItem('kvita-lang');if(s==='en'||s==='es')lang=s;}catch(e){}
var li=function(){return lang==='en'?1:0;};
var img=document.getElementById('ctl-img'),ob=document.getElementById('out-btn'),ot=document.getElementById('out-txt'),out=ob.parentNode;
function show(b){
  last=b;var a=C[scr].b[b];ob.innerHTML=NAMES[b];
  ot.textContent=a?a[li()]:(lang==='en'?'Nothing on this screen':'Sin uso en esta pantalla');
  document.querySelectorAll('.k').forEach(function(k){k.classList.toggle('is-on',k.dataset.b===b);k.classList.toggle('none',!C[scr].b[k.dataset.b]);});
  out.classList.remove('flash');void out.offsetWidth;out.classList.add('flash');
}
function setScreen(s){
  scr=s;img.src=C[s].img;img.alt=C[s].alt[li()];
  document.querySelectorAll('.tab').forEach(function(t){t.setAttribute('aria-selected',t.dataset.s===s?'true':'false');});
  show(C[s].b[last]?last:'x');
}
document.querySelectorAll('.tab').forEach(function(t){t.addEventListener('click',function(){setScreen(t.dataset.s);});});
document.querySelectorAll('.k').forEach(function(k){k.addEventListener('click',function(){show(k.dataset.b);});});
function table(){if(!document.querySelector(".ctl__table").open)return;
  var T=lang==='en'?['Button','Favourites','Live','Saved video','Keyboard']:['Botón','Favoritos','Directo','Video guardado','Teclado'];
  var h='<table><thead><tr>'+T.map(function(x){return '<th>'+x+'</th>';}).join('')+'</tr></thead><tbody>';
  Object.keys(NAMES).forEach(function(b){h+='<tr><td><b>'+NAMES[b]+'</b></td>'+['fav','live','vod','kb'].map(function(s){var a=C[s].b[b];return '<td>'+(a?a[li()]:'—')+'</td>';}).join('')+'</tr>';});
  document.getElementById('ctl-table').innerHTML=h+'</tbody></table>';
}
function setTexts(l){var D=l==='en'?EN:ES;document.querySelectorAll('[data-i18n]').forEach(function(el){var k=el.getAttribute('data-i18n');if(D[k]!=null)el.innerHTML=D[k];});}
/* reserve the larger of the two languages, so switching never moves the page */
var LOCK_H='h1,.foot__info p,.row p,.card__body,.legend,.step,.step p,.row,.grp,.plates .intro,.plates figcaption,.story__head p,.ctl__head p,.inst__text p,.inst__text figcaption,h2,h3,.lead,.facts,.qbody,.ans,.foot__info>div,.legal p,.ctl__table summary';
var LOCK_W='.btn,.tab,.legend a,.foot nav a,.link';
function lockSizes(){
  var hs=[].slice.call(document.querySelectorAll(LOCK_H)),ws=[].slice.call(document.querySelectorAll(LOCK_W));
  hs.forEach(function(e){e.style.minHeight='';});ws.forEach(function(e){e.style.minWidth='';});
  var H=hs.map(function(){return 0;}),W=ws.map(function(){return 0;});
  ['es','en'].forEach(function(l){setTexts(l);
    hs.forEach(function(e,i){H[i]=Math.max(H[i],e.getBoundingClientRect().height);});
    ws.forEach(function(e,i){W[i]=Math.max(W[i],e.getBoundingClientRect().width);});});
  setTexts(lang);
  hs.forEach(function(e,i){if(H[i])e.style.minHeight=Math.ceil(H[i])+'px';});
  ws.forEach(function(e,i){if(W[i])e.style.minWidth=Math.ceil(W[i])+'px';});
}
var lt;window.addEventListener('resize',function(){clearTimeout(lt);lt=setTimeout(lockSizes,200);});
if(document.fonts&&document.fonts.ready)document.fonts.ready.then(lockSizes);
document.querySelectorAll('.cards details').forEach(function(d){d.addEventListener('toggle',function(){if(d.open)lockSizes();});});
function applyLang(){
  document.documentElement.lang=lang;setTexts(lang);

  document.querySelector('.lang').innerHTML=lang==='en'?'ES · <b>EN</b>':'<b>ES</b> · EN';
  document.title=lang==='en'?'KVita: Kick on your PS Vita':'KVita: Kick en tu PS Vita';
  setScreen(scr);table();
}
document.querySelector('.ctl__table').addEventListener('toggle',table);
document.querySelector('.lang').addEventListener('click',function(){lang=lang==='en'?'es':'en';try{localStorage.setItem('kvita-lang',lang);}catch(e){}applyLang();});
applyLang();lockSizes();

/* clock in the legend, like the console's */
var ck=document.querySelector('.clock');function tick(){ck.textContent=new Date().toLocaleTimeString('es-MX',{hour:'numeric',minute:'2-digit',hour12:false});}tick();setInterval(tick,15000);

/* entrances */
var io=new IntersectionObserver(function(es){es.forEach(function(e){if(e.isIntersecting){e.target.classList.add('in');io.unobserve(e.target);}});},{rootMargin:'0px 0px -10% 0px'});
document.querySelectorAll('.rise').forEach(function(el){io.observe(el);});
document.querySelectorAll('.step,.row,.cards details').forEach(function(el,i){el.classList.add('rise');el.style.setProperty('--d',i%4);io.observe(el);});

/* pinned story: swap the screen as each step reaches the middle */
var shots=document.querySelectorAll('.screen img');
var so=new IntersectionObserver(function(es){es.forEach(function(e){if(e.isIntersecting){var k=e.target.dataset.k;shots.forEach(function(s){s.classList.toggle('on',s.dataset.k===k);});}});},{rootMargin:'-45% 0px -45% 0px'});
document.querySelectorAll('.step').forEach(function(s){so.observe(s);});
})();
