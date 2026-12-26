; Syntax highlighting for the C subset grammar.
(comment) @comment
(preproc) @preproc

[
  "int" "void" "char" "long" "short" "unsigned" "signed" "float" "double"
  "const" "static" "struct"
] @type

[
  "return" "if" "else" "while" "for" "do" "break" "continue" "sizeof"
] @keyword

(function_def name: (identifier) @function)
(struct_def name: (identifier) @type)
(postfix (primary (identifier) @function) (postfix_op "("))
(parameter name: (identifier) @variable)
(declarator name: (identifier) @variable)

(number) @number
(string) @string
(charlit) @string
(unary_op) @operator
(assign_op) @operator
[ "+" "-" "*" "/" "%" "==" "!=" "<" ">" "<=" ">=" "&&" "||" "|" "&" "^" "<<" ">>" "!" "~" ] @operator
