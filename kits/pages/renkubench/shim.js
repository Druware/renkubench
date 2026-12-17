/*
 * shim.js: result shim injected by rb_httpd into every index.html it serves (SPEC §5.4.6).
 *
 * Port of the SHIM of the perf780 harness's srv.py (unchanged code, including its diagnostic
 * resource logging), plus the completion signal for wklrun: the top document's title becomes
 * "RB-DONE <what>" 1 s after RESULTJSON-END (Speedometer) or after JetStream's POST /report.
 *
 * MIT License
 *
 * Copyright (c) 2026 Druware
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of this software
 * and associated documentation files (the "Software"), to deal in the Software without
 * restriction, including without limitation the rights to use, copy, modify, merge, publish,
 * distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all copies or
 * substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING
 * BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
 * NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
 * DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 */
/*LOSTSHIM*/(function(){
if(!/nowakelockpatch/.test(location.search)){try{Object.defineProperty(Navigator.prototype,'wakeLock',{get:function(){return undefined}});}catch(e){}}
var q=[],busy=0,t0=Date.now();
function send(m){ try{ (new Image()).src='/__log?m='+encodeURIComponent(((Date.now()-t0)/1000).toFixed(1)+' '+(window===top?'top':'frame')+' '+m).slice(0,1800)+'&r='+Math.random(); }catch(e){} }
window.__smlog=send;
function done(what){ try{ top.document.title='RB-DONE '+what; }catch(e){} }
if(window===top&&window.fetch){ var of=window.fetch; window.fetch=function(u,o){ var p=of.apply(this,arguments); if(String(u).indexOf('/report')>=0&&o&&o.method==='POST') p.then(function(){done('report');},function(){done('report-fail');}); return p; }; }
function rname(t){ return (t.tagName||'?')+' '+(t.src||t.href||''); }
window.addEventListener('error',function(e){ var t=e.target; if(t&&t!==window&&t.tagName) send('RESERR '+rname(t)); },true);
window.addEventListener('load',function(e){ var t=e.target; if(t&&t!==window&&t.tagName==='SCRIPT') send('RESLOAD '+rname(t)); },true);
document.addEventListener('DOMContentLoaded',function(){ if(window!==top){ var s=[].map.call(document.scripts,function(x){return x.src.replace(/.*\//,'')}); send('DCL scripts='+s.join(',')); } });
window.addEventListener('load',function(){ if(window!==top) send('WINLOAD'); });
function hook(w){ if(w.__hooked) return; try{ w.__hooked=1;
 w.addEventListener('error',function(e){ send('ERROR '+e.message+' @'+e.filename+':'+e.lineno+':'+e.colno+' '+(e.error&&e.error.stack||'').slice(0,400)); });
 w.addEventListener('unhandledrejection',function(e){ send('REJECT '+(e.reason&&(e.reason.stack||e.reason))); });
 ['error','warn','log'].forEach(function(k){ var o=w.console[k]; w.console[k]=function(){ try{ send('console.'+k+' '+Array.prototype.slice.call(arguments).map(function(a){return a&&a.stack?a.stack:String(a)}).join(' ')); }catch(e){} return o.apply(w.console,arguments); }; });
}catch(e){} }
hook(window);
var last='';
setInterval(function(){ try{ for(var i=0;i<window.frames.length;i++) hook(window.frames[i]); }catch(e){}
 var a=document.getElementById('info-label'), b=document.getElementById('info-progress'), r=document.getElementById('result-number');
 var s=(a?a.textContent:'')+' | '+(b?b.style.width+b.textContent:'')+' | '+(r?r.textContent:'')+' | '+location.hash;
 if(s!==last){ last=s; send('STATE '+s);
 if(r&&r.textContent&&!window.__dumped){ window.__dumped=1; try{ var j=JSON.stringify(benchmarkClient._formattedJSONResult({modern:true})); for(var i=0;i<j.length;i+=450) (function(i){ setTimeout(function(){ send('RESULTJSON['+(i/450)+'] '+j.substr(i,450)); },(i/450)*60); })(i); setTimeout(function(){send('RESULTJSON-END '+j.length);},(j.length/450+2)*60); setTimeout(function(){done('speedometer');},(j.length/450+2)*60+1000); }catch(e){ send('RESULTJSON-FAIL '+e); setTimeout(function(){done('speedometer-fail');},1000); } } } },500);
setInterval(function(){ send('HEARTBEAT'); },5000);
})();
