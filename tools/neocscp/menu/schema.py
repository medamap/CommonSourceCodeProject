"""Full Draft 2020-12 structural validation plus independent semantic checks elsewhere."""
from pathlib import Path
from ..canonical import strict_load,Refusal

def validate_schema(name,value):
    from jsonschema import Draft202012Validator
    schema=strict_load((Path(__file__).parent/'schemas'/(name+'.schema.json')).read_bytes())
    Draft202012Validator.check_schema(schema)
    errors=list(Draft202012Validator(schema).iter_errors(value))
    if errors:raise Refusal('MENU_SCHEMA',str(errors[0].message))
    return True
