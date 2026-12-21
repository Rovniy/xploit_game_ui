// new Image(width, height): an <img> of the document, as in a browser, with the
// prototype of HTMLImageElement.
(() => {
  function Image(width, height) {
    if (new.target === undefined) {
      throw new TypeError(
        "Failed to construct 'Image': Please use the 'new' operator, this DOM object constructor cannot be called as a function.");
    }
    const image = document.createElement('img');
    if (width !== undefined) {
      image.width = width;
    }
    if (height !== undefined) {
      image.height = height;
    }
    return image;
  }
  Image.prototype = HTMLImageElement.prototype;
  Object.defineProperty(globalThis, 'Image', {value: Image, writable: true, configurable: true});
})();
