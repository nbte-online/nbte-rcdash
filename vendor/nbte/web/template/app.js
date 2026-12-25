/* @NAME@: the car's speed, engine speed and gear, and a button that opens a pop-up. */
(function () {
    'use strict';

    function show(id, value) {
        document.getElementById(id).textContent = value === null ? '--' : value;
    }

    nbte.car.watch(function (car) {
        show('speed', car && car.speed);
        show('rpm', car && car.rpm);
        show('gear', car && car.gear);
    });

    document.getElementById('hello').addEventListener('click', function () {
        nbte.notify('Hello from @NAME@');
    });
}());
