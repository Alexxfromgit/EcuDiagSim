const three = new URL("../resources/vehicle-viewer/vendor/three.module.min.js", import.meta.url).href;

export function resolve(specifier, context, nextResolve) {
    return nextResolve(specifier === "three" ? three : specifier, context);
}
