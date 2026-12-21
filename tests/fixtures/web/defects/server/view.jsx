export function Post({ body }) {
    return <div dangerouslySetInnerHTML={{ __html: body }} />;
}

export function show(element, message) {
    element.innerHTML = `<p>${message}</p>`;
}
