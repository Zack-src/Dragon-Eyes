import {forwardRef} from "react";

export const TextField = forwardRef((props, ref) => <input ref={ref} {...props} />);
