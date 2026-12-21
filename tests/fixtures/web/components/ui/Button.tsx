const base = "inline-flex items-center";

const variants = {
    outline: "border border-black bg-white px-4 hover:bg-gray",
    danger: "bg-red text-white font-bold px-4",
};

export const Button = ({variant, children, ...rest}) => (
    <button className={`${base} ${variants[variant]}`} {...rest}>{children}</button>
);
