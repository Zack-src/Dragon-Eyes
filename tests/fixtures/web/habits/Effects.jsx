import {useEffect, useRef} from 'react';

export function Leaky({onResize, delay}) {
    useEffect(() => {
        window.addEventListener('resize', onResize);
    }, [onResize]);
    useEffect(() => {
        window.addEventListener('scroll', () => onResize());
        return () => window.removeEventListener('scroll', () => onResize());
    }, [onResize]);
    useEffect(() => {
        setInterval(onResize, delay);
    }, [onResize, delay]);
    return <div>fuites</div>;
}

export function Tidy({onResize, delay, events}) {
    const socket = useRef(null);
    useEffect(() => {
        window.addEventListener('resize', onResize);
        const timer = setInterval(onResize, delay);
        return () => {
            window.removeEventListener('resize', onResize);
            clearInterval(timer);
        };
    }, [onResize, delay]);
    useEffect(() => {
        events.forEach((name) => document.addEventListener(name, onResize));
        return () => events.forEach((name) => document.removeEventListener(name, onResize));
    }, [events, onResize]);
    useEffect(() => {
        const controller = new AbortController();
        window.addEventListener('focus', onResize, {signal: controller.signal});
        document.addEventListener('click', onResize, {once: true});
        return () => controller.abort();
    }, [onResize]);
    useEffect(() => {
        socket.current = new WebSocket('wss://exemple.fr');
        socket.current.addEventListener('message', onResize);
        const image = new Image();
        image.addEventListener('load', onResize);
        return () => socket.current.close();
    }, [onResize]);
    return <div>propre</div>;
}
