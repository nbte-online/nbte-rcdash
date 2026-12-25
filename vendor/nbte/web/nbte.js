/* nbte.js - the client library of web apps on the BMW NBT Evo head unit (docs: web-apps.md in the SDK).
 *
 *   <script src="/nbte/nbte.js"></script>
 *   nbte.car.watch(function (car) { ... car.rpm, car.speed, car.gear ... });
 *   nbte.notify("Oil is warm");                          a pop-up over any screen
 *   nbte.cluster.show("Weather", ["Kyiv 21 C"]);         a list on the instrument cluster (6WB)
 *   nbte.cluster.hide();
 *
 * The Browser app on the head unit serves this file and answers the calls; `nbte web serve` does the same on a computer
 * with made-up car data. Plain ES5: the engine on the head unit is old. MIT licence.
 */
(function (root) {
    'use strict';

    var CAR_MS = 250;
    var app = location.pathname.split('/')[1] || '';
    var GEARS = ['', 'N', 'R', 'P', 'D'];

    /* done(error, answer): one request to the head unit; it answers within a second or not at all. */
    function request(method, path, body, done) {
        var r = new XMLHttpRequest();
        r.open(method, path, true);
        r.timeout = 1500;
        r.setRequestHeader('X-NBTE', '1');
        if (body !== null) r.setRequestHeader('Content-Type', 'text/plain; charset=utf-8');
        r.onreadystatechange = function () {
            var answer = null;
            if (r.readyState !== 4) return;
            if (r.status !== 200) { done(new Error('nbte: ' + (r.status || 'no answer'))); return; }
            try { answer = JSON.parse(r.responseText); } catch (e) { done(e); return; }
            done(null, answer);
        };
        r.send(body);
    }

    function number(value) { return typeof value === 'number' && isFinite(value) ? value : null; }

    /* 1..4 are N, R, P, D; from 5 the gear of the manual mode: D1, D2 ... */
    function gearName(n) {
        if (n === null || n < 1) return null;
        return n < GEARS.length ? GEARS[n] : 'D' + (n - 4);
    }

    function carFrom(answer) {
        var cds = {}, name, fuel;
        for (name in answer.cds) {
            if (!Object.prototype.hasOwnProperty.call(answer.cds, name)) continue;
            try { cds[name] = JSON.parse(answer.cds[name]); } catch (e) { cds[name] = null; }
        }
        function value(item, key) { return cds[item] ? number(cds[item][key]) : null; }
        fuel = (cds['sensors.fuel'] && cds['sensors.fuel'].fuel) || {};
        return {
            rpm: value('engine.RPMSpeed', 'RPMSpeed'),
            speed: value('driving.speedActual', 'speedActual'),
            gear: gearName(value('driving.gear', 'gear')),
            fuel: number(fuel.tanklevel),
            range: number(fuel.range),
            mode: answer.mode || null,
            gps: answer.gps || null,
            cds: cds
        };
    }

    var watchers = [], timer = 0, last = null;

    function poll() {
        timer = 0;
        request('GET', '/nbte/car', null, function (error, answer) {
            var i, list = watchers.slice();
            if (!error) last = carFrom(answer);
            for (i = 0; i < list.length; i++) list[i](error ? null : last);
            if (watchers.length && !timer) timer = setTimeout(poll, error ? 1000 : CAR_MS);
        });
    }

    function checkText(text) {
        if (/[^\x20-\x7e]/.test(text)) throw new Error('nbte: only Latin letters, digits and signs can be shown there');
        return text;
    }

    function noop() {}

    root.nbte = {
        app: app,
        car: {
            /* Calls fn(car) about four times a second, fn(null) when the head unit does not answer. A value the car
             * has not sent is null. Returns a function that ends it. */
            watch: function (fn) {
                watchers.push(fn);
                if (watchers.length === 1 && !timer) timer = setTimeout(poll, 0);
                return function () {
                    var i = watchers.indexOf(fn);
                    if (i >= 0) watchers.splice(i, 1);
                };
            },
            /* The newest values, null before the first. */
            last: function () { return last; }
        },
        /* A pop-up of at most 60 characters with a button that opens this app. */
        notify: function (text, done) {
            request('POST', '/nbte/notify/' + app, checkText(String(text)).slice(0, 60), done || noop);
        },
        cluster: {
            /* A title and up to three rows; it goes away when the app leaves the screen. */
            show: function (title, rows, done) {
                var lines = [title].concat(rows || []).slice(0, 4), i;
                for (i = 0; i < lines.length; i++) lines[i] = String(lines[i]).replace(/[\r\n]+/g, ' ').slice(0, 48);
                request('POST', '/nbte/list/' + app, lines.join('\n'), done || noop);
            },
            hide: function (done) { request('POST', '/nbte/list/' + app, '', done || noop); }
        }
    };
}(window));
